/* 
 *  Squeezelite - lightweight headless squeezebox emulator
 *
 *  (c) Adrian Smith 2012-2015, triode1@btinternet.com
 *      Ralph Irving 2015-2026, ralph_irving@hotmail.com
 *  
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 * 
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 * Additions (c) Paul Hermann, 2015-2026 under the same license terms
 *   -Control of Raspberry pi GPIO for amplifier power
 *   -Launch script on power status change from LMS
 */

#include "squeezelite.h"
#include "slimproto.h"
#if COREAUDIO
#include <fcntl.h>   // F_FULLFSYNC, for the -N file and its stamp (replace_file)
#include <netdb.h>   // getaddrinfo, for lookup_server
#endif

static log_level loglevel;

#define SQUEEZENETWORK "mysqueezebox.com:3483"

#define PORT 3483

#define MAXBUF 4096

#if SL_LITTLE_ENDIAN
#define LOCAL_PLAYER_IP   0x0100007f // 127.0.0.1
#define LOCAL_PLAYER_PORT 0x9b0d     // 3483
#else
#define LOCAL_PLAYER_IP   0x7f000001 // 127.0.0.1
#define LOCAL_PLAYER_PORT 0x0d9b     // 3483
#endif

static sockfd sock = -1;
static in_addr_t slimproto_ip = 0;

extern struct buffer *streambuf;
extern struct buffer *outputbuf;

extern struct streamstate stream;
extern struct outputstate output;
extern struct decodestate decode;

extern struct codec *codecs[];
#if IR
extern struct irstate ir;
#endif

event_event wake_e;

#define LOCK_S   mutex_lock(streambuf->mutex)
#define UNLOCK_S mutex_unlock(streambuf->mutex)
#define LOCK_O   mutex_lock(outputbuf->mutex)
#define UNLOCK_O mutex_unlock(outputbuf->mutex)
#define LOCK_D   mutex_lock(decode.mutex)
#define UNLOCK_D mutex_unlock(decode.mutex)
#if IR
#define LOCK_I   mutex_lock(ir.mutex)
#define UNLOCK_I mutex_unlock(ir.mutex)
#endif

static struct {
	u32_t updated;
	u32_t stream_start;
	u32_t stream_full;
	u32_t stream_size;
	u64_t stream_bytes;
	u32_t output_full;
	u32_t output_size;
	u32_t frames_played;
	u32_t device_frames;
	u32_t current_sample_rate;
	u32_t last;
	stream_state stream_state;
} status;

int autostart;
bool sentSTMu, sentSTMo, sentSTMl;
u32_t new_server;
char *new_server_cap;
#define PLAYER_NAME_LEN 64
char player_name[PLAYER_NAME_LEN + 1] = "";
const char *name_file = NULL;
#if COREAUDIO
// LMS owns the player's name (LyrionPlay, Simon 2026-10-15). Set once LMS has this player's name:
// the -N file held a name at start (squeezelite wrote it from LMS), LMS set one since, or the player
// offered its name and the offer was written (LMS's pref is that name then, whether or not it answers:
// name_offered). Until then the -n name is offered, for a new player.
static bool name_from_lms = false;
// The servers that have named the player, kept beside the -N file as "<file>.server": one line each,
// the oldest first, its IPv4 address, then a space and its LMS server_uuid when it answered for one.
// Only those servers get the empty answer: the loop needs a rename LMS holds for this player, and only
// a server the player was connected to can hold one (LMS keeps a disconnected player, and its held
// rename, for 300 s: Slimproto.pm $forget_disconnected_time), and every server it was connected to
// is in the stamp: it named the player, or was offered the name (an offer equal to LMS's name
// changes nothing there, so LMS sends nothing back; name_offered stamps the offer itself). All of
// them, not only the last: a rename held by A while the player went to B and came back is the loop
// again. Any other server (the Server setting changed, a new LMS, LMS's serv switch)
// is offered the name, as upstream offers it, so the player keeps its name there instead of taking
// that server's default (SqueezeLiteMac). Slimproto carries no server identity, so the UUID is asked
// at each connect by LMS's discovery request sent to the server's own address (ask_server_uuid): one
// server reached at two addresses (a hostname giving a LAN address at home, a Tailscale one away) is
// one server. No stamp (a name file from before it, or 0.3.x's adopted one) keeps the empty answer;
// the next name LMS sends stamps it.
#define SERVER_UUID_LEN 63
#define NAME_SERVERS 8
struct name_server { in_addr_t ip; char uuid[SERVER_UUID_LEN + 1]; };
static struct name_server name_servers[NAME_SERVERS];
static int name_server_count = 0;
static char *name_server_file = NULL;
// the connected server's UUID, "" when it did not answer
static char server_uuid[SERVER_UUID_LEN + 1] = "";
#endif

// whether every byte was written (LyrionPlay: process_setd stamps a server only for a name offer that was)
bool send_packet(u8_t *packet, size_t len) {
	u8_t *ptr = packet;
	unsigned try = 0;
	ssize_t n;
	int error;

	while (len) {
		n = send(sock, ptr, len, MSG_NOSIGNAL);
		if (n <= 0) {
			error = last_error();
#if WIN
			if (n < 0 && (error == ERROR_WOULDBLOCK || error == WSAENOTCONN) && try < 10) {
#else
			if (n < 0 && error == ERROR_WOULDBLOCK && try < 10) {
#endif
				LOG_DEBUG("retrying (%d) writing to socket", ++try);
				usleep(1000);
				continue;
			}
			LOG_WARN("failed writing to socket: %s", strerror(last_error()));
			return false;
		}
		ptr += n;
		len -= n;
	}
	return true;
}

static void sendHELO(bool reconnect, const char *fixed_cap, const char *var_cap, u8_t mac[6]) {
	#define BASE_CAP "Model=squeezelite,AccuratePlayPoints=1,HasDigitalOut=1,HasPolarityInversion=1,Balance=1,Firmware=" VERSION
	#define SSL_CAP "CanHTTPS=1"
	const char *base_cap;
	struct HELO_packet pkt;
	
#if USE_SSL
#if !LINKALL && !NO_SSLSYM
	if (ssl_loaded) base_cap = SSL_CAP "," BASE_CAP;
	else base_cap = BASE_CAP;
#endif	
	base_cap = SSL_CAP "," BASE_CAP;
#else
	base_cap = BASE_CAP;
#endif	

	memset(&pkt, 0, sizeof(pkt));
	memcpy(&pkt.opcode, "HELO", 4);
	pkt.length = htonl(sizeof(struct HELO_packet) - 8 + strlen(base_cap) + strlen(fixed_cap) + strlen(var_cap));
	pkt.deviceid = 12; // squeezeplay
	pkt.revision = 0;
	packn(&pkt.wlan_channellist, reconnect ? 0x4000 : 0x0000);
	packN(&pkt.bytes_received_H, (u64_t)status.stream_bytes >> 32);
	packN(&pkt.bytes_received_L, (u64_t)status.stream_bytes & 0xffffffff);
	memcpy(pkt.mac, mac, 6);

	LOG_INFO("mac: %02x:%02x:%02x:%02x:%02x:%02x", pkt.mac[0], pkt.mac[1], pkt.mac[2], pkt.mac[3], pkt.mac[4], pkt.mac[5]);

	LOG_INFO("cap: %s%s%s", base_cap, fixed_cap, var_cap);

	send_packet((u8_t *)&pkt, sizeof(pkt));
	send_packet((u8_t *)base_cap, strlen(base_cap));
	send_packet((u8_t *)fixed_cap, strlen(fixed_cap));
	send_packet((u8_t *)var_cap, strlen(var_cap));
}

static void sendSTAT(const char *event, u32_t server_timestamp) {
	struct STAT_packet pkt;
	u32_t now = gettime_ms();
	u32_t ms_played;

	if (status.current_sample_rate && status.frames_played && status.frames_played > status.device_frames) {
		ms_played = (u32_t)(((u64_t)(status.frames_played - status.device_frames) * (u64_t)1000) / (u64_t)status.current_sample_rate);
		if (now > status.updated) ms_played += (now - status.updated);
		LOG_SDEBUG("ms_played: %u (frames_played: %u device_frames: %u)", ms_played, status.frames_played, status.device_frames);
	} else if (status.frames_played && now > status.stream_start) {
		ms_played = now - status.stream_start;
		LOG_SDEBUG("ms_played: %u using elapsed time (frames_played: %u device_frames: %u)", ms_played, status.frames_played, status.device_frames);
	} else {
		LOG_SDEBUG("ms_played: 0");
		ms_played = 0;
	}
	
	memset(&pkt, 0, sizeof(struct STAT_packet));
	memcpy(&pkt.opcode, "STAT", 4);
	pkt.length = htonl(sizeof(struct STAT_packet) - 8);
	memcpy(&pkt.event, event, 4);
	// num_crlf
	// mas_initialized; mas_mode;
	packN(&pkt.stream_buffer_fullness, status.stream_full);
	packN(&pkt.stream_buffer_size, status.stream_size);
	packN(&pkt.bytes_received_H, (u64_t)status.stream_bytes >> 32);
	packN(&pkt.bytes_received_L, (u64_t)status.stream_bytes & 0xffffffff);
	pkt.signal_strength = 0xffff;
	packN(&pkt.jiffies, now);
	packN(&pkt.output_buffer_size, status.output_size);
	packN(&pkt.output_buffer_fullness, status.output_full);
	packN(&pkt.elapsed_seconds, ms_played / 1000);
	// voltage;
	packN(&pkt.elapsed_milliseconds, ms_played);
	pkt.server_timestamp = server_timestamp; // keep this is server format - don't unpack/pack
	// error_code;

	LOG_DEBUG("STAT: %s", event);

	if (loglevel == lSDEBUG) {
		LOG_SDEBUG("received bytesL: %u streambuf: %u outputbuf: %u calc elapsed: %u real elapsed: %u (diff: %d) device: %u delay: %d",
				   (u32_t)status.stream_bytes, status.stream_full, status.output_full, ms_played, now - status.stream_start,
				   ms_played - now + status.stream_start, status.device_frames * 1000 / status.current_sample_rate, now - status.updated);
	}

	send_packet((u8_t *)&pkt, sizeof(pkt));
}

static void sendDSCO(disconnect_code disconnect) {
	struct DSCO_packet pkt;

	memset(&pkt, 0, sizeof(pkt));
	memcpy(&pkt.opcode, "DSCO", 4);
	pkt.length = htonl(sizeof(pkt) - 8);
	pkt.reason = disconnect & 0xFF;

	LOG_DEBUG("DSCO: %d", disconnect);

	send_packet((u8_t *)&pkt, sizeof(pkt));
}

static void sendRESP(const char *header, size_t len) {
	struct RESP_header pkt_header;

	memset(&pkt_header, 0, sizeof(pkt_header));
	memcpy(&pkt_header.opcode, "RESP", 4);
	pkt_header.length = htonl(sizeof(pkt_header) + len - 8);

	LOG_DEBUG("RESP");

	send_packet((u8_t *)&pkt_header, sizeof(pkt_header));
	send_packet((u8_t *)header, len);
}

static void sendMETA(const char *meta, size_t len) {
	struct META_header pkt_header;

	memset(&pkt_header, 0, sizeof(pkt_header));
	memcpy(&pkt_header.opcode, "META", 4);
	pkt_header.length = htonl(sizeof(pkt_header) + len - 8);

	LOG_DEBUG("META");

	send_packet((u8_t *)&pkt_header, sizeof(pkt_header));
	send_packet((u8_t *)meta, len);
}

static bool sendSETDName(const char *name) {
	struct SETD_header pkt_header;
	bool sent;

	memset(&pkt_header, 0, sizeof(pkt_header));
	memcpy(&pkt_header.opcode, "SETD", 4);

	pkt_header.id = 0; // id 0 is playername S:P:Squeezebox2
	pkt_header.length = htonl(sizeof(pkt_header) + strlen(name) + 1 - 8);

	LOG_DEBUG("set playername: %s", name);

	sent = send_packet((u8_t *)&pkt_header, sizeof(pkt_header));
	return send_packet((u8_t *)name, strlen(name) + 1) && sent;
}

#if IR
void sendIR(u32_t code, u32_t ts) {
	struct IR_packet pkt;

	memset(&pkt, 0, sizeof(pkt));
	memcpy(&pkt.opcode, "IR  ", 4);
	pkt.length = htonl(sizeof(pkt) - 8);

	packN(&pkt.jiffies, ts);
	pkt.ir_code = htonl(code);

	LOG_DEBUG("IR: ir code: 0x%x ts: %u", code, ts);

	send_packet((u8_t *)&pkt, sizeof(pkt));
}
#endif

static void process_strm(u8_t *pkt, int len) {
	bool flushed;
	struct strm_packet *strm = (struct strm_packet *)pkt;

	LOG_DEBUG("strm command %c", strm->command);

	switch(strm->command) {
	case 't':
		sendSTAT("STMt", strm->replay_gain); // STMt replay_gain is no longer used to track latency, but support it
		break;
	case 'q':
		decode_flush();
		output_flush();
		status.frames_played = 0;
		stream_disconnect();
		sendSTAT("STMf", 0);
		buf_flush(streambuf);
#if COREAUDIO
		ca_lms_strm('q', 0); // LMS stopped: the device's level from before its fade (A PAUSE LEAVES THE DEVICE ALONE)
#endif
		break;
	case 'f': 
		{
			decode_flush();
			// we can have fully finished the current streaming, that's still a flush
			flushed = output_flush_streaming();
			if (stream_disconnect() || flushed) {
				sendSTAT("STMf", 0);
			}
			buf_flush(streambuf);
			break;
		}
	case 'p':
		{
			unsigned interval = unpackN(&strm->replay_gain);
			LOCK_O;
			output.pause_frames = interval * status.current_sample_rate / 1000;
			if (interval) {
				output.state = OUTPUT_PAUSE_FRAMES;
			} else if (output.state != OUTPUT_OFF) {
				output.state = OUTPUT_STOPPED;
				output.stop_time = gettime_ms();
			}
			UNLOCK_O;
			if (!interval) sendSTAT("STMp", 0);
			LOG_DEBUG("pause interval: %u", interval);
#if COREAUDIO
			ca_lms_strm('p', interval);
#endif
		}
		break;
	case 'a':
		{
			unsigned interval = unpackN(&strm->replay_gain);
			LOCK_O;
			output.skip_frames = interval * status.current_sample_rate / 1000;
			output.state = OUTPUT_SKIP_FRAMES;				
			UNLOCK_O;
			LOG_DEBUG("skip ahead interval: %u", interval);
		}
		break;
	case 'u':
		{
			unsigned jiffies = unpackN(&strm->replay_gain);
			LOCK_O;
			output.state = jiffies ? OUTPUT_START_AT : OUTPUT_RUNNING;
			output.start_at = jiffies;
			UNLOCK_O;

			LOG_DEBUG("unpause at: %u now: %u", jiffies, gettime_ms());
			sendSTAT("STMr", 0);
#if COREAUDIO
			ca_lms_strm('u', 0); // a resume: its fade up in the samples, the device's level kept
#endif
		}
		break;
	case 's':
		{
			unsigned header_len = len - sizeof(struct strm_packet);
			char *header = (char *)(pkt + sizeof(struct strm_packet));
			in_addr_t ip = (in_addr_t)strm->server_ip; // keep in network byte order
			u16_t port = strm->server_port; // keep in network byte order
			if (ip == 0) ip = slimproto_ip; 
#if COREAUDIO
			ca_lms_strm('s', 0);
#endif

			LOG_DEBUG("strm s autostart: %c transition period: %u transition type: %u codec: %c", 
					  strm->autostart, strm->transition_period, strm->transition_type - '0', strm->format);
			
			autostart = strm->autostart - '0';

			sendSTAT("STMf", 0);
			if (header_len > MAX_HEADER -1) {
				LOG_WARN("header too long: %u", header_len);
				break;
			}
			if (strm->format != '?') {
				codec_open(strm->format, strm->pcm_sample_size, strm->pcm_sample_rate, strm->pcm_channels, strm->pcm_endianness);
			} else if (autostart >= 2) {
				// extension to slimproto to allow server to detect codec from response header and send back in codc message
				LOG_DEBUG("streaming unknown codec");
			} else {
				LOG_WARN("unknown codec requires autostart >= 2");
				break;
			}
			if (ip == LOCAL_PLAYER_IP && port == LOCAL_PLAYER_PORT) {
				// extension to slimproto for LocalPlayer - header is filename not http header, don't expect cont
				stream_file(header, header_len, strm->threshold * 1024);
				autostart -= 2;
			} else {
				stream_sock(ip, port, strm->flags & 0x20, 
						    strm->format == 'o' || strm->format == 'u' || (strm->format == 'f' && strm->pcm_sample_size == 'o'),
							header, header_len, strm->threshold * 1024, autostart >= 2);
			}
			sendSTAT("STMc", 0);
			sentSTMu = sentSTMo = sentSTMl = false;
			LOCK_O;
			output.threshold = strm->output_threshold;
			output.next_replay_gain = unpackN(&strm->replay_gain);
			output.fade_mode = strm->transition_type - '0';
			output.fade_secs = strm->transition_period;
			output.invert    = (strm->flags & 0x03) == 0x03;
			output.channels  = (strm->flags & 0x0c) >> 2;
			LOG_DEBUG("set fade mode: %u, channels: %u, invert: %u", output.fade_mode, output.channels, output.invert);
			UNLOCK_O;
		}
		break;
	default:
		LOG_WARN("unhandled strm %c", strm->command);
		break;
	}
}

static void process_cont(u8_t *pkt, int len) {
	struct cont_packet *cont = (struct cont_packet *)pkt;
	cont->metaint = unpackN(&cont->metaint);

	LOG_DEBUG("cont metaint: %u loop: %u", cont->metaint, cont->loop);

	if (autostart > 1) {
		autostart -= 2;
		LOCK_S;
		if (stream.state == STREAMING_WAIT) {
			stream.state = STREAMING_BUFFERING;
			stream.meta_interval = stream.meta_next = cont->metaint;
		}
		UNLOCK_S;
		wake_controller();
	}
}

static void process_codc(u8_t *pkt, int len) {
	struct codc_packet *codc = (struct codc_packet *)pkt;

	LOG_DEBUG("codc: %c", codc->format);
	codec_open(codc->format, codc->pcm_sample_size, codc->pcm_sample_rate, codc->pcm_channels, codc->pcm_endianness);
}

static void process_aude(u8_t *pkt, int len) {
	struct aude_packet *aude = (struct aude_packet *)pkt;

	LOG_DEBUG("enable spdif: %d dac: %d", aude->enable_spdif, aude->enable_dac);

	LOCK_O;
	if (!aude->enable_spdif && output.state != OUTPUT_OFF) {
		output.state = OUTPUT_OFF;
	}
	if (aude->enable_spdif && output.state == OUTPUT_OFF && !output.idle_to) {
		output.state = OUTPUT_STOPPED;
		output.stop_time = gettime_ms();
	}
	UNLOCK_O;
}

static void process_audg(u8_t *pkt, int len) {
	struct audg_packet *audg = (struct audg_packet *)pkt;
	audg->gainL = unpackN(&audg->gainL);
	audg->gainR = unpackN(&audg->gainR);

	LOG_DEBUG("audg gainL: %u gainR: %u adjust: %u", audg->gainL, audg->gainR, audg->adjust);

#if COREAUDIO
	output.volume_fixed = !audg->adjust; // device volume is left alone when LMS fixes the output level
#endif
	set_volume(audg->adjust ? audg->gainL : FIXED_ONE, audg->adjust ? audg->gainR : FIXED_ONE);
}

#if COREAUDIO
// Whether a server that named the player is the connected one. Both UUIDs known: they decide, so a
// new LMS at an old address is another server and one LMS at two addresses is one. Otherwise the
// address decides.
static bool is_connected_server(const struct name_server *s) {
	if (s->uuid[0] && server_uuid[0]) return strcmp(s->uuid, server_uuid) == 0;
	return s->ip == slimproto_ip;
}

// Whether the connected server has named the player. No stamp counts as yes (the empty answer, as
// before the stamp).
static bool named_by_this_server(void) {
	int i;
	if (!name_server_count) return true;
	for (i = 0; i < name_server_count; i++) {
		if (is_connected_server(&name_servers[i])) return true;
	}
	return false;
}

// The connected server named the player: its line moves last. Its line is the one at this address
// whose UUID does not differ (the same server, or one that did not answer then); a connect that got
// no UUID keeps the one the line has, so one lost reply does not turn the stamp back into an address.
// A new server is added, and past NAME_SERVERS the oldest is dropped (a held rename lasts 300 s).
static void add_name_server(void) {
	struct name_server s;
	int i;
	s.ip = slimproto_ip;
	strcpy(s.uuid, server_uuid);
	for (i = name_server_count - 1; i >= 0; i--) {
		if (name_servers[i].ip == s.ip &&
			(!s.uuid[0] || !name_servers[i].uuid[0] || !strcmp(name_servers[i].uuid, s.uuid))) {
			if (!s.uuid[0]) strcpy(s.uuid, name_servers[i].uuid);
			break;
		}
	}
	if (i < 0) {
		if (name_server_count < NAME_SERVERS) i = name_server_count++;
		else i = 0;
	}
	memmove(&name_servers[i], &name_servers[i + 1], (name_server_count - 1 - i) * sizeof(s));
	name_servers[name_server_count - 1] = s;
}

// The name file and the stamp are written as "<path>.tmp", flushed to the disk itself, then renamed
// over the file, so a write cut short (a full disk, a power cut) leaves the old file or the new one,
// whole: an empty name file would read as a new player and offer the -n name over LMS's, an empty
// stamp as none. On a Mac fsync leaves the data in the drive's cache, which a power cut can lose, or
// write after the rename; F_FULLFSYNC flushes it (a file system without it, a network share, gets
// fsync). A file that already holds the text is not written: LMS sends its name at every connect, and
// a flush took ~4 ms here (measured 2026-10-15) on the thread that then handles LMS's strm and audg.
static bool file_holds(const char *path, const char *text) {
	char held[1024];
	size_t n, len = strlen(text);
	FILE *fp;
	if (len >= sizeof(held) || !(fp = fopen(path, "r"))) return false;
	n = fread(held, 1, sizeof(held), fp);
	fclose(fp);
	return n == len && !memcmp(held, text, len);
}

static bool flush_to_disk(int fd) {
#ifdef F_FULLFSYNC
	if (fcntl(fd, F_FULLFSYNC) == 0) return true;
#endif
	return fsync(fd) == 0;
}

static bool replace_file(const char *path, const char *text) {
	char tmp[PATH_MAX];
	FILE *fp;
	bool ok;
	if ((size_t)snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= sizeof(tmp) || !(fp = fopen(tmp, "w"))) return false;
	fputs(text, fp);
	ok = fflush(fp) == 0 && !ferror(fp) && flush_to_disk(fileno(fp));
	if (fclose(fp) != 0) ok = false;
	if (ok && rename(tmp, path) == 0) return true;
	unlink(tmp);
	return false;
}

// the name LMS has, into the -N file; whether the file holds it
static bool store_name(void) {
	if (file_holds(name_file, player_name)) return true;
	if (!replace_file(name_file, player_name)) {
		LOG_WARN("unable to store new name in %s", name_file);
		return false;
	}
	LOG_INFO("storing name in %s", name_file);
	return true;
}

// the servers, after the name file, so a failed write leaves an older stamp, which at worst offers
// a server the name instead of the empty answer (and that offer stamps it)
static void store_name_servers(void) {
	char text[NAME_SERVERS * (INET_ADDRSTRLEN + SERVER_UUID_LEN + 2) + 1] = "";
	size_t used = 0;
	int i, n;
	if (!name_server_file) return;
	for (i = 0; i < name_server_count; i++) {
		struct in_addr addr;
		addr.s_addr = name_servers[i].ip;
		n = snprintf(text + used, sizeof(text) - used, "%s%s%s\n", inet_ntoa(addr), name_servers[i].uuid[0] ? " " : "",
					 name_servers[i].uuid);
		if (n < 0 || (size_t)n >= sizeof(text) - used) break;   // cannot happen: a line is at most 80 bytes
		used += n;
	}
	if (i == name_server_count && (file_holds(name_server_file, text) || replace_file(name_server_file, text))) return;
	LOG_WARN("unable to store the name's servers in %s", name_server_file);
}

// a line that is not an address is skipped; none readable is no stamp
static void load_name_servers(void) {
	char line[INET_ADDRSTRLEN + SERVER_UUID_LEN + 3];
	FILE *fp;
	if (!name_server_file || !(fp = fopen(name_server_file, "r"))) return;
	while (name_server_count < NAME_SERVERS && fgets(line, sizeof(line), fp)) {
		struct name_server *s = &name_servers[name_server_count];
		char *uuid;
		line[strcspn(line, "\r\n")] = '\0';
		uuid = strchr(line, ' ');
		if (uuid) *uuid++ = '\0';
		s->ip = inet_addr(line);
		if (s->ip == INADDR_NONE || !s->ip) continue;
		strncpy(s->uuid, uuid ? uuid : "", SERVER_UUID_LEN);
		s->uuid[SERVER_UUID_LEN] = '\0';
		name_server_count++;
	}
	fclose(fp);
}

// LMS's discovery answer: 'E', then TLVs (4-byte tag, 1-byte length, value; Slim/Networking/
// Discovery.pm). The UUID tag's value into uuid, "" when there is none or it is not one line of
// printable characters.
static void parse_server_uuid(const u8_t *reply, int len, char *uuid) {
	int i = 1;
	uuid[0] = '\0';
	if (len < 1 || reply[0] != 'E') return;
	while (i + 5 <= len) {
		int n = reply[i + 4];
		if (i + 5 + n > len) return;
		if (!memcmp(reply + i, "UUID", 4) && n > 0 && n <= SERVER_UUID_LEN) {
			int j;
			for (j = 0; j < n; j++) {
				if (reply[i + 5 + j] <= ' ' || reply[i + 5 + j] > '~') return;
			}
			memcpy(uuid, reply + i + 5, n);
			uuid[n] = '\0';
			return;
		}
		i += 5 + n;
	}
}

// asks the server at ip for its server_uuid with LMS's discovery request, sent to that address only
// (measured 2026-10-15: 11-26 ms over Tailscale); two tries of 250 ms, then "" and the address decides
static void ask_server_uuid(in_addr_t ip, u16_t port) {
	static const char request[] = "eUUID";  // 'e', then the tag with length 0
	struct sockaddr_in addr;
	sockfd s = socket(AF_INET, SOCK_DGRAM, 0);
	int try;
	server_uuid[0] = '\0';
	if (s < 0) return;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = ip;
	addr.sin_port = htons(port);
	for (try = 0; try < 2 && !server_uuid[0]; try++) {
		struct pollfd pollinfo = { s, POLLIN, 0 };
		if (sendto(s, request, sizeof(request), 0, (struct sockaddr *)&addr, sizeof(addr)) < 0) break;
		while (poll(&pollinfo, 1, 250) == 1) {
			u8_t reply[512];
			struct sockaddr_in from;
			socklen_t fromlen = sizeof(from);
			int n = recvfrom(s, (char *)reply, sizeof(reply), 0, (struct sockaddr *)&from, &fromlen);
			if (n > 0 && from.sin_addr.s_addr == ip) {
				parse_server_uuid(reply, n, server_uuid);
				break;
			}
		}
	}
	closesocket(s);
	LOG_INFO("server uuid: %s", server_uuid[0] ? server_uuid : "(no answer)");
}

// A name cut to what fgets reads back from the -N file at the next start (PLAYER_NAME_LEN - 1 bytes),
// at a whole UTF-8 character: LMS keeps a name of any length, and a cut inside a character left a
// file the app cannot read as UTF-8 (it showed no name), and offered that cut to other servers. The
// same 63 bytes of whole characters as the app's PlayerSettings.fitName.
static void fit_name(char *name) {
	size_t len = strlen(name), last;
	unsigned need;
	if (len > PLAYER_NAME_LEN - 1) len = PLAYER_NAME_LEN - 1;
	if (len) {
		// the last character's lead byte, at most 3 continuation bytes back, and its length
		last = len - 1;
		while (last > 0 && len - last < 4 && ((u8_t)name[last] & 0xC0) == 0x80) last--;
		need = (u8_t)name[last] >= 0xF0 ? 4 : (u8_t)name[last] >= 0xE0 ? 3 : (u8_t)name[last] >= 0xC0 ? 2 : 1;
		if (len - last < need) len = last;
	}
	name[len] = '\0';
}

// whether the n bytes are UTF-8 throughout, every character whole, as strict as the app's reader
// (no overlong form, no UTF-16 surrogate, nothing past U+10FFFF: the second byte's range by lead
// byte, Unicode table 3-7; /code-review 2026-11-22 finding 5)
static bool utf8_whole(const char *s, size_t n) {
	size_t i = 0;
	while (i < n) {
		u8_t c = (u8_t)s[i], lo = 0x80, hi = 0xBF;
		size_t more = c < 0x80 ? 0 : c >= 0xC2 && c <= 0xDF ? 1 : c >= 0xE0 && c <= 0xEF ? 2 : c >= 0xF0 && c <= 0xF4 ? 3 : 9;
		if (more == 9 || n - i <= more) return false;   // not a lead byte, or the character runs past the end
		if (c == 0xE0) lo = 0xA0;
		else if (c == 0xED) hi = 0x9F;
		else if (c == 0xF0) lo = 0x90;
		else if (c == 0xF4) hi = 0x8F;
		if (more && ((u8_t)s[i + 1] < lo || (u8_t)s[i + 1] > hi)) return false;
		for (size_t k = 1; k <= more; k++) if (((u8_t)s[i + k] & 0xC0) != 0x80) return false;
		i += more + 1;
	}
	return true;
}

// LMS's name as UTF-8 in name (PLAYER_NAME_LEN + 1 bytes), from the len bytes of its setd. LMS 9.1 and
// 9.2 send the name they hold UNENCODED after the empty answer (playerSettingsFrame) and at a stop with
// a rename held: pack('Z*') of the decoded pref, so é or ü came in Latin-1 (and a character above
// U+00FF failed in LMS: GitHub issue #1, AN EMPTY NAME ANSWER GETS LMS'S NAME BACK). Stored as sent, the
// app read that file as no name, and fit_name took a last é for a cut character ("Café" -> "Caf"). A
// name that is not UTF-8 is read as Latin-1, each byte its own character; one that is is taken as it is.
// Cut to PLAYER_NAME_LEN bytes here; fit_name cuts it to whole characters after.
// RESIDUAL, accepted (/code-review 2026-11-22 (2), ledger `A LATIN-1 NAME THAT READS AS UTF-8`): LMS's
// rename hook sends UTF-8 and these two paths Latin-1, with nothing to tell them apart, so a Latin-1 name
// whose bytes are also valid UTF-8 is read as UTF-8: an uppercase accented letter or ß (C2-DF) right
// before a symbol in A0-BF (NBSP ° ² · º « »), "SALÓ·" (D3 B7) -> "SALӷ" (U+04F7). No such name seen.
static void utf8_name(char *name, const char *data, size_t len) {
	size_t n = strnlen(data, len), out = 0;
	if (utf8_whole(data, n)) {
		if (n > PLAYER_NAME_LEN) n = PLAYER_NAME_LEN;
		memcpy(name, data, n);
		name[n] = '\0';
		return;
	}
	for (size_t i = 0; i < n; i++) {
		u8_t c = (u8_t)data[i];
		if (out + (c < 0x80 ? 1 : 2) > PLAYER_NAME_LEN) break;
		if (c < 0x80) {
			name[out++] = (char)c;
		} else {
			name[out++] = (char)(0xC0 | (c >> 6));
			name[out++] = (char)(0x80 | (c & 0x3F));
		}
	}
	name[out] = '\0';
}

// The player's name offered to LMS and written in full: LMS's pref is that name now, whether or not it
// answers (an offer equal to it gets no answer: Prefs::Base::set), so this server has the player's name
// and can hold a rename from now on: stamped, as for a name LMS sends. A new player's -n offer names it
// too: stamped only by LMS's answer before, a player LMS already knew by its -n name (its first name
// write failed, or the connection dropped before LMS's answer came) was offered the name at every
// connect and never stamped, so a rename held there met the offer: the loop. An offer that was not
// written (the connection already gone) changes nothing.
static void name_offered(void) {
	name_from_lms = true;
	add_name_server();
	if (name_file && store_name()) store_name_servers();
}
#endif

static void process_setd(u8_t *pkt, int len) {
	struct setd_packet *setd = (struct setd_packet *)pkt;

	// handle player name query and change
	if (setd->id == 0) {
		if (len == 5) {
#if COREAUDIO
			// LMS asks at every (re)connect. Upstream answers with this player's name, and LMS takes it
			// as a rename and sends it back; a rename made in LMS while the player played is held by
			// LMS until it stops, so after a reconnect both names were in flight and LMS and the player
			// confirmed each other's for good (2026-10-15, ~150 a second on the DragonFly). An empty
			// answer has LMS send its own name instead (Squeezebox2.pm playerSettingsFrame), so only
			// LMS's name ever moves. A new player offers its -n name, which LMS takes; a server that has
			// not named it is offered the name the player has (named_by_this_server). Either offer,
			// written in full, names the player there (name_offered).
			if (name_from_lms && named_by_this_server()) {
				sendSETDName("");
			} else
#endif
			if (strlen(player_name)) {
#if COREAUDIO
				if (sendSETDName(player_name)) name_offered();
#else
				sendSETDName(player_name);
#endif
			}
		} else if (len > 5) {
#if COREAUDIO
			name_from_lms = true;
			add_name_server();
#endif
#if COREAUDIO
			utf8_name(player_name, setd->data, (size_t)len - 5);
			fit_name(player_name);
			// the name as held and stored (UTF-8), not LMS's bytes, which can be Latin-1
			LOG_INFO("set name: %s", player_name);
#else
			strncpy(player_name, setd->data, PLAYER_NAME_LEN);
			player_name[PLAYER_NAME_LEN] = '\0';
			LOG_INFO("set name: %s", setd->data);
#endif
			// confirm change to server
			sendSETDName(setd->data);
			// write name to name_file if -N option set
			if (name_file) {
#if COREAUDIO
				if (store_name()) store_name_servers();
#else
				FILE *fp = fopen(name_file, "w");
				if (fp) {
					LOG_INFO("storing name in %s", name_file);
					fputs(player_name, fp);
					fclose(fp);
				} else {
					LOG_WARN("unable to store new name in %s", name_file);
				}
#endif
			}
		}
	}
}

#define SYNC_CAP ",SyncgroupID="
#define SYNC_CAP_LEN 13

static void process_serv(u8_t *pkt, int len) {
	struct serv_packet *serv = (struct serv_packet *)pkt;

	unsigned slimproto_port = 0;
	char squeezeserver[] = SQUEEZENETWORK;
	
	if(pkt[4] == 0 && pkt[5] == 0 && pkt[6] == 0 && pkt[7] == 1) {
		server_addr(squeezeserver, &new_server, &slimproto_port);
	} else {
		new_server = serv->server_ip;
	}

	LOG_INFO("switch server");

	if (len - sizeof(struct serv_packet) == 10) {
		if (!new_server_cap) {
			new_server_cap = malloc(SYNC_CAP_LEN + 10 + 1);
		}
		new_server_cap[0] = '\0';
		strcat(new_server_cap, SYNC_CAP);
		strncat(new_server_cap, (const char *)(pkt + sizeof(struct serv_packet)), 10);
	} else {
		if (new_server_cap) {
			free(new_server_cap);
			new_server_cap = NULL;
		}
	}		
}

struct handler {
	char opcode[5];
	void (*handler)(u8_t *, int);
};

static struct handler handlers[] = {
	{ "strm", process_strm },
	{ "cont", process_cont },
	{ "codc", process_codc },
	{ "aude", process_aude },
	{ "audg", process_audg },
	{ "setd", process_setd },
	{ "serv", process_serv },
	{ "",     NULL  },
};

static void process(u8_t *pack, int len) {
	struct handler *h = handlers;
	while (h->handler && strncmp((char *)pack, h->opcode, 4)) { h++; }

	if (h->handler) {
		LOG_DEBUG("%s", h->opcode);
		h->handler(pack, len);
	} else {
		pack[4] = '\0';
		LOG_WARN("unhandled %s", (char *)pack);
	}
}

static bool running;

static void slimproto_run() {
	static u8_t buffer[MAXBUF];
	int  expect = 0;
	int  got    = 0;
	u32_t now;
	static u32_t last = 0;
	event_handle ehandles[2];
	int timeouts = 0;

	set_readwake_handles(ehandles, sock, wake_e);

	while (running && !new_server) {

		bool wake = false;
		event_type ev;

		if ((ev = wait_readwake(ehandles, 1000)) != EVENT_TIMEOUT) {
	
			if (ev == EVENT_READ) {

				if (expect > 0) {
					int n = recv(sock, buffer + got, expect, 0);
					if (n <= 0) {
						if (n < 0 && last_error() == ERROR_WOULDBLOCK) {
							continue;
						}
						LOG_INFO("error reading from socket: %s", n ? strerror(last_error()) : "closed");
						return;
					}
					expect -= n;
					got += n;
					if (expect == 0) {
						process(buffer, got);
						got = 0;
					}
				} else if (expect == 0) {
					int n = recv(sock, buffer + got, 2 - got, 0);
					if (n <= 0) {
						if (n < 0 && last_error() == ERROR_WOULDBLOCK) {
							continue;
						}
						LOG_INFO("error reading from socket: %s", n ? strerror(last_error()) : "closed");
						return;
					}
					got += n;
					if (got == 2) {
						expect = buffer[0] << 8 | buffer[1]; // length pack 'n'
						got = 0;
						if (expect > MAXBUF) {
							LOG_ERROR("FATAL: slimproto packet too big: %d > %d", expect, MAXBUF);
							return;
						}
					}
				} else {
					LOG_ERROR("FATAL: negative expect");
					return;
				}

			}

			if (ev == EVENT_WAKE) {
				wake = true;
			}

			timeouts = 0;

		} else if (++timeouts > 35) {

			// expect message from server every 5 seconds, but 30 seconds on mysb.com so timeout after 35 seconds
			LOG_INFO("No messages from server - connection dead");
			return;
		}

		// update playback state when woken or every 100ms
		now = gettime_ms();

		if (wake || now - last > 100 || last > now) {
			bool _sendSTMs = false;
			bool _sendDSCO = false;
			bool _sendRESP = false;
			bool _sendMETA = false;
			bool _sendSTMd = false;
			bool _sendSTMt = false;
			bool _sendSTMl = false;
			bool _sendSTMu = false;
			bool _sendSTMo = false;
			bool _sendSTMn = false;
			bool _stream_disconnect = false;
			bool _start_output = false;
			decode_state _decode_state;
			disconnect_code disconnect_code;
			static char header[MAX_HEADER];
			size_t header_len = 0;
#if IR
			bool _sendIR   = false;
			u32_t ir_code, ir_ts;
#endif
			last = now;


			LOCK_S;
			status.stream_full = _buf_used(streambuf);
			status.stream_size = streambuf->size;
			status.stream_bytes = stream.bytes;
			status.stream_state = stream.state;
						
			if (stream.state == DISCONNECT) {
				disconnect_code = stream.disconnect;
				stream.state = STOPPED;
				_sendDSCO = true;
			}
			if (!stream.sent_headers && 
				(stream.state == STREAMING_HTTP || stream.state == STREAMING_WAIT || stream.state == STREAMING_BUFFERING)) {
				header_len = stream.header_len;
				memcpy(header, stream.header, header_len);
				_sendRESP = true;
				stream.sent_headers = true;
			}
			if (stream.meta_send) {
				header_len = stream.header_len;
				memcpy(header, stream.header, header_len);
				_sendMETA = true;
				stream.meta_send = false;
			}
			UNLOCK_S;

			LOCK_D;
			if ((status.stream_state == STREAMING_HTTP || status.stream_state == STREAMING_FILE ||
				(status.stream_state == DISCONNECT && stream.disconnect == DISCONNECT_OK)) &&
				!sentSTMl && decode.state == DECODE_READY) {
				if (autostart == 0) {
					decode.state = DECODE_RUNNING;
					_sendSTMl = true;
					sentSTMl = true;
				} else if (autostart == 1) {
					decode.state = DECODE_RUNNING;
					_start_output = true;
				}
				// autostart 2 and 3 require cont to be received first
			}
			if (decode.state == DECODE_COMPLETE || decode.state == DECODE_ERROR) {
				if (decode.state == DECODE_COMPLETE) _sendSTMd = true;
				if (decode.state == DECODE_ERROR)    _sendSTMn = true;
				decode.state = DECODE_STOPPED;
				if (status.stream_state == STREAMING_HTTP || status.stream_state == STREAMING_FILE) {
					_stream_disconnect = true;
				}
			}
			_decode_state = decode.state;
			UNLOCK_D;
			
			LOCK_O;
			status.output_full = _buf_used(outputbuf);
			status.output_size = outputbuf->size;
			status.frames_played = output.frames_played_dmp;
			status.current_sample_rate = output.current_sample_rate;
			status.updated = output.updated;
			status.device_frames = output.device_frames;
			
			if (output.track_started) {
				_sendSTMs = true;
				output.track_started = false;
				status.stream_start = output.track_start_time;
			}
#if PORTAUDIO
			if (output.pa_reopen) {
				_pa_open();
				output.pa_reopen = false;
			}
#endif
#if COREAUDIO
			if (output.ca_reopen) {
				// cleared first: _ca_open unlocks, and the new IOProc may raise it again meanwhile
				output.ca_reopen = false;
				_ca_open();
			}
#endif
			if (_start_output && (output.state == OUTPUT_STOPPED || output.state == OUTPUT_OFF)) {
				output.state = OUTPUT_BUFFER;
			}
			if (output.state == OUTPUT_RUNNING && !sentSTMu && status.output_full == 0 && status.stream_state <= DISCONNECT &&
				_decode_state == DECODE_STOPPED) {

				_sendSTMu = true;
				sentSTMu = true;
				LOG_DEBUG("output underrun");
				output.state = OUTPUT_STOPPED;
				output.stop_time = now;
			}
			if (output.state == OUTPUT_RUNNING && !sentSTMo && status.output_full == 0 && status.stream_state == STREAMING_HTTP) {

				_sendSTMo = true;
				sentSTMo = true;
			}
			if (output.state == OUTPUT_STOPPED && output.idle_to && (now - output.stop_time > output.idle_to)) {
				output.state = OUTPUT_OFF;
				LOG_DEBUG("output timeout");
			}
			if (output.state == OUTPUT_RUNNING && now - status.last > 1000) {
				_sendSTMt = true;
				status.last = now;
			}
			UNLOCK_O;

#if COREAUDIO
			ca_report_format(); // DoP or PCM, for the agent's menu: it takes the output lock itself
#endif

#if IR
			LOCK_I;
			if (ir.code) {
				_sendIR = true;
				ir_code = ir.code;
				ir_ts   = ir.ts;
				ir.code = 0;
			}
			UNLOCK_I;
#endif

			if (_stream_disconnect) stream_disconnect();

			// send packets once locks released as packet sending can block
			if (_sendDSCO) sendDSCO(disconnect_code);
			if (_sendSTMs) sendSTAT("STMs", 0);
			if (_sendSTMd) sendSTAT("STMd", 0);
			if (_sendSTMt) sendSTAT("STMt", 0);
			if (_sendSTMl) sendSTAT("STMl", 0);
			if (_sendSTMu) sendSTAT("STMu", 0);
			if (_sendSTMo) sendSTAT("STMo", 0);
			if (_sendSTMn) sendSTAT("STMn", 0);
			if (_sendRESP) sendRESP(header, header_len);
			if (_sendMETA) sendMETA(header, header_len);
#if IR
			if (_sendIR)   sendIR(ir_code, ir_ts);
#endif
		}
	}
}

// called from other threads to wake state machine above
void wake_controller(void) {
	wake_signal(wake_e);
}

in_addr_t discover_server(char *default_server) {
	struct sockaddr_in d;
	struct sockaddr_in s;
	char *buf;
	struct pollfd pollinfo;
	unsigned port;

	int disc_sock = socket(AF_INET, SOCK_DGRAM, 0);

	socklen_t enable = 1;
	setsockopt(disc_sock, SOL_SOCKET, SO_BROADCAST, (const void *)&enable, sizeof(enable));

	buf = "e";

	memset(&d, 0, sizeof(d));
	d.sin_family = AF_INET;
	d.sin_port = htons(PORT);
	d.sin_addr.s_addr = htonl(INADDR_BROADCAST);

	pollinfo.fd = disc_sock;
	pollinfo.events = POLLIN;

	do {

		LOG_INFO("sending discovery");
		memset(&s, 0, sizeof(s));

		if (sendto(disc_sock, buf, 1, 0, (struct sockaddr *)&d, sizeof(d)) < 0) {
			LOG_INFO("error sending disovery");
		}

		if (poll(&pollinfo, 1, 5000) == 1) {
			char readbuf[10];
			socklen_t slen = sizeof(s);
			recvfrom(disc_sock, readbuf, 10, 0, (struct sockaddr *)&s, &slen);
			LOG_INFO("got response from: %s:%d", inet_ntoa(s.sin_addr), ntohs(s.sin_port));
		}

		if (default_server) {
			server_addr(default_server, &s.sin_addr.s_addr, &port);
		}

	} while (s.sin_addr.s_addr == 0 && running);

	closesocket(disc_sock);

	return s.sin_addr.s_addr;
}

#define FIXED_CAP_LEN 256
#define VAR_CAP_LEN   128

// -n and the -N file; split out of slimproto() so the name rules can be tested (tests/test_slimproto_name.c)
static void load_player_name(const char *name, const char *namefile) {
	if (name) {
		strncpy(player_name, name, PLAYER_NAME_LEN);
		player_name[PLAYER_NAME_LEN] = '\0';
	}

	if (namefile) {
		FILE *fp;
		name_file = namefile;
#if COREAUDIO
		name_server_file = malloc(strlen(namefile) + sizeof(".server"));
		if (name_server_file) {
			strcpy(name_server_file, namefile);
			strcat(name_server_file, ".server");
		}
#endif
		fp = fopen(namefile, "r");
		if (fp) {
			if (!fgets(player_name, PLAYER_NAME_LEN, fp)) {
				player_name[PLAYER_NAME_LEN] = '\0';
			} else {
				// strip any \n from fgets response
				int len = strlen(player_name);
				if (len > 0 && player_name[len - 1] == '\n') {
					player_name[len - 1] = '\0';
				}
#if COREAUDIO
				// a file written inside a character by 0.4.8-0.4.11 (a long LMS name) reads to the last
				// whole one; the next name LMS sends writes it again (store_name: it differs)
				fit_name(player_name);
#endif
				LOG_INFO("retrieved name %s from %s", player_name, name_file);
#if COREAUDIO
				name_from_lms = strlen(player_name) > 0;
				// an empty file: the -n name, as upstream when fgets reads nothing
				if (!name_from_lms && name) {
					strncpy(player_name, name, PLAYER_NAME_LEN);
					player_name[PLAYER_NAME_LEN] = '\0';
				}
#endif
			}
			fclose(fp);
		}
#if COREAUDIO
		// whatever the name file holds: the -n name offered to a server the stamp names is sent back,
		// and the stamp written then must keep the other servers
		load_name_servers();
#endif
	}
}

#if COREAUDIO
// A sleep of `seconds` between connects that ends as soon as the engine is stopped (slimproto_stop): a SIGTERM
// while LMS was out of reach went into upstream's whole sleep(5), the agent killed the engine after 3 s, and an
// On meanwhile failed (ON WHILE THE OLD AGENT IS STILL STOPPING)
static void sleep_while_running(unsigned seconds) {
	for (unsigned i = 0; i < seconds * 10 && running; i++) usleep(100000);
}

// The server's address from its name, again after a connect failed, so a move between networks is followed (plex
// is its Tailscale address away and its LAN address at home; upstream kept the address found at the start until
// the engine restarted). As server_addr, but with no strtok, which other threads use. 0 when the name gives none.
static in_addr_t lookup_server(const char *server) {
	char host[256];
	struct addrinfo hints, *res = NULL;
	in_addr_t ip = 0;
	size_t n = strcspn(server, ":");
	if (n == 0 || n >= sizeof(host)) return 0;
	memcpy(host, server, n);
	host[n] = '\0';
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	if (getaddrinfo(host, NULL, &hints, &res) == 0 && res && res->ai_addr) {
		ip = ((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr;
	}
	if (res) freeaddrinfo(res);
	return ip;
}
#endif

void slimproto(log_level level, char *server, u8_t mac[6], const char *name, const char *namefile, const char *modelname, int maxSampleRate) {
	struct sockaddr_in serv_addr;
	static char fixed_cap[FIXED_CAP_LEN], var_cap[VAR_CAP_LEN] = "";
	bool reconnect = false;
	unsigned failed_connect = 0;
	unsigned slimproto_port = 0;
	in_addr_t previous_server = 0;
	int i;
#if COREAUDIO
	in_addr_t named_ip = 0;   // the address the -s name gave: only that one is looked up again
#endif

	memset(&status, 0, sizeof(status));

	wake_create(wake_e);

	loglevel = level;
	running = true;

	if (server) {
		server_addr(server, &slimproto_ip, &slimproto_port);
	}

	if (!slimproto_ip) {
		slimproto_ip = discover_server(server);
	}

	if (!slimproto_port) {
		slimproto_port = PORT;
	}

#if COREAUDIO
	if (server) named_ip = slimproto_ip;
#endif

	load_player_name(name, namefile);

	if (!running) return;

	LOCK_O;
	snprintf(fixed_cap, FIXED_CAP_LEN, ",ModelName=%s,MaxSampleRate=%u", modelname ? modelname : MODEL_NAME_STRING,
#if RESAMPLE
			 ((maxSampleRate > 0) ? maxSampleRate : output.supported_rates[0]));
#else
			 ((maxSampleRate > 0 && maxSampleRate < output.supported_rates[0]) ? maxSampleRate : output.supported_rates[0]));
#endif
	
	for (i = 0; i < MAX_CODECS; i++) {
		if (codecs[i] && codecs[i]->id && strlen(fixed_cap) < FIXED_CAP_LEN - 10) {
			strcat(fixed_cap, ",");
			strcat(fixed_cap, codecs[i]->types);
		}
	}
	UNLOCK_O;

	memset(&serv_addr, 0, sizeof(serv_addr));
	serv_addr.sin_family = AF_INET;
	serv_addr.sin_addr.s_addr = slimproto_ip;
	serv_addr.sin_port = htons(slimproto_port);

	LOG_INFO("connecting to %s:%d", inet_ntoa(serv_addr.sin_addr), ntohs(serv_addr.sin_port));

	new_server = 0;

	while (running) {

		if (new_server) {
			previous_server = slimproto_ip;
			slimproto_ip = serv_addr.sin_addr.s_addr = new_server;
			LOG_INFO("switching server to %s:%d", inet_ntoa(serv_addr.sin_addr), ntohs(serv_addr.sin_port));
			new_server = 0;
			reconnect = false;
		}

		sock = socket(AF_INET, SOCK_STREAM, 0);

		set_nonblock(sock);
		set_nosigpipe(sock);

		if (connect_timeout(sock, (struct sockaddr *) &serv_addr, sizeof(serv_addr), 5) != 0) {

			if (previous_server) {
				slimproto_ip = serv_addr.sin_addr.s_addr = previous_server;
				LOG_INFO("new server not reachable, reverting to previous server %s:%d", inet_ntoa(serv_addr.sin_addr), ntohs(serv_addr.sin_port));
			} else {
				LOG_INFO("unable to connect to server %u", failed_connect);
#if COREAUDIO
				sleep_while_running(5);
				// the server named at the start (-s) is looked up again (lookup_server); not one LMS
				// switched the player to (serv), which stays as upstream has it
				if (server && running && slimproto_ip == named_ip) {
					in_addr_t ip = lookup_server(server);
					if (ip && ip != slimproto_ip) {
						slimproto_ip = serv_addr.sin_addr.s_addr = named_ip = ip;
						LOG_INFO("server %s now at %s", server, inet_ntoa(serv_addr.sin_addr));
					}
				}
#else
				sleep(5);
#endif
			}

			// rediscover server if it was not set at startup
			if (!server && ++failed_connect > 5) {
				slimproto_ip = serv_addr.sin_addr.s_addr = discover_server(NULL);
			}

		} else {

			struct sockaddr_in our_addr;
			socklen_t len;

			LOG_INFO("connected");
#if COREAUDIO
			// before the HELO: LMS asks for the name after it (named_by_this_server)
			ask_server_uuid(slimproto_ip, PORT);
#endif

			var_cap[0] = '\0';
			failed_connect = 0;

			// check if this is a local player now we are connected & signal to server via 'loc' format
			// this requires LocalPlayer server plugin to enable direct file access
			len = sizeof(our_addr);
			getsockname(sock, (struct sockaddr *) &our_addr, &len);

			if (our_addr.sin_addr.s_addr == serv_addr.sin_addr.s_addr) {
				LOG_INFO("local player");
				strcat(var_cap, ",loc");
			}

			// add on any capablity to be sent to the new server
			if (new_server_cap) {
				strcat(var_cap, new_server_cap);
				free(new_server_cap);
				new_server_cap = NULL;
			}

			sendHELO(reconnect, fixed_cap, var_cap, mac);

			slimproto_run();

			if (!reconnect) {
				reconnect = true;
			}

			usleep(100000);
		}

		previous_server = 0;

		closesocket(sock);
	}
}

void slimproto_stop(void) {
	LOG_INFO("slimproto stop");
	running = false;
}
