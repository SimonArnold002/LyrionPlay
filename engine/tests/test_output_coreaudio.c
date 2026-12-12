/*
 * (c) 2026 CrystalGipsy, for LyrionPlay. GNU General Public License v3 or later, as the
 * engine it tests (../LICENSE.txt).
 *
 * Regression suite for output_coreaudio.c, run against a fake HAL: no audio device is touched.
 *
 * The file is compiled with its HAL calls, clock, sleeps and stdout redirected to the fakes below
 * (OCA_SOURCE names it, so the suite can be built against an older copy to prove a test fails
 * there). It is linked with upstream's output.c, buffer.c, output_pack.c and dop.c, unchanged, so
 * the IOProc drives the real _output_frames, output_flush, gain and DoP markers. Until 2026-10-11
 * the suite carried hand-made copies of _output_frames and output_flush instead, and twice a rule
 * missing from a copy hid a bug (/code-review 2026-10-11 (2) finding 4, (3) finding 5).
 *
 * The fake HAL behaves as the real HAL was measured to behave:
 *   - removing a property listener waits for a call of it that is in flight (macOS 26.7.1,
 *     2026-10-10: 1001 ms for a listener that slept 1 s);
 *   - notifications arrive on the HAL's own thread, also for this process's own changes;
 *   - setting kAudioDevicePropertyHogMode toggles it (AudioHardware.h: the value is ignored);
 *   - a device's dB property can read the top of its range at every level while its scalar moves,
 *     and the HAL's scalar/dB conversion can follow another taper than the dB property, agreeing
 *     only at the ends (2026-10-14: the Melomania P100's stuck 0.00 dB; the MacBook Pro Speakers'
 *     -24.08 dB property against -39.03 dB converted; fdev stuck_db, curved_conversion);
 *   - a change is announced to a property's listeners one at a time (notify), one per channel
 *     control on a device with two (chan_volume).
 *
 * Two kinds of test:
 *   - named tests, one per behaviour or past finding; those of A PAUSE LEAVES THE DEVICE ALONE ("pause:")
 *     play LMS 9.2's own volume code, modelled here, and the agent against the engine;
 *   - the scenario matrix ("matrix"): every combination of the last track, the gap, the next track,
 *     when the decoder finds it, an interruption, a rate delay and a gapless follower, played
 *     through LMS's strm commands as slimproto.c runs them, with every frame the device got checked
 *     against the invariants in check_invariants (no DoP pattern at a PCM rate, the format of the
 *     silence around each track, to the idle release's close, music only at its own rate and in
 *     order, no stretched delay, one rate switch when the decoder was in time). The monitor thread
 *     is gated there, so a stop or a new album can land at an exact point: before it notices the
 *     play, during its wait for the decoder, or inside the open.
 *
 * Each test, and each scenario, runs in its own child process, so no state leaks between them and
 * a hang is caught by a timeout instead of stopping the suite. Prints one line per test and a
 * summary line; exits 0 only if every test passed. `./test_output_coreaudio <words>` runs the
 * tests whose name contains them, `./test_output_coreaudio -<name>` all but the one of that name
 * (`-matrix`: all but the long matrix); `MATRIX_ONE=<n> VERBOSE=1 ./test_output_coreaudio matrix` replays
 * one scenario with the engine's log and the device's frames; `MATRIX_SIG=<dir>` writes every
 * scenario's frames, to diff two builds (write_sig). "pause: matrix" is the pause tests' own (pm_run);
 * `PAUSE_DIFF=<dir>` writes its scenarios' device calls instead of running the tests, to compare two
 * engines (scripts/tests/diff_pause_volume.sh).
 *
 * Anti-run, to see a new test fail on the code before a fix (from engine/, into another file so
 * the suite's own binary is left alone):
 *   cc -arch arm64 -O1 -std=gnu99 -D_FORTIFY_SOURCE=0 -DCOREAUDIO -DDSD -DRESAMPLE -DLINKALL \
 *      -DALAC -DOPUS -DNO_MAD -I. -I../deps/out/include -DOCA_SOURCE='"/path/to/old/output_coreaudio.c"' \
 *      -o /tmp/oca-old tests/test_output_coreaudio.c output.c buffer.c output_pack.c dop.c \
 *      -framework CoreAudio -framework CoreFoundation
 */
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static Boolean fake_HasProperty(AudioObjectID, const AudioObjectPropertyAddress *);
static OSStatus fake_GetPropertyData(AudioObjectID, const AudioObjectPropertyAddress *, UInt32, const void *, UInt32 *, void *);
static OSStatus fake_GetPropertyDataSize(AudioObjectID, const AudioObjectPropertyAddress *, UInt32, const void *, UInt32 *);
static OSStatus fake_SetPropertyData(AudioObjectID, const AudioObjectPropertyAddress *, UInt32, const void *, UInt32, const void *);
static OSStatus fake_IsPropertySettable(AudioObjectID, const AudioObjectPropertyAddress *, Boolean *);
static OSStatus fake_AddPropertyListener(AudioObjectID, const AudioObjectPropertyAddress *, AudioObjectPropertyListenerProc, void *);
static OSStatus fake_RemovePropertyListener(AudioObjectID, const AudioObjectPropertyAddress *, AudioObjectPropertyListenerProc, void *);
static OSStatus fake_CreateIOProcID(AudioObjectID, AudioDeviceIOProc, void *, AudioDeviceIOProcID *);
static OSStatus fake_DestroyIOProcID(AudioObjectID, AudioDeviceIOProcID);
static OSStatus fake_DeviceStart(AudioObjectID, AudioDeviceIOProcID);
static OSStatus fake_DeviceStop(AudioObjectID, AudioDeviceIOProcID);
static uint64_t fake_clock_ns(clockid_t);
static unsigned fake_sleep(unsigned);
static int fake_usleep(useconds_t);
static int fake_printf(const char *, ...);
static int fake_fflush(FILE *);
static int fake_pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);

#define AudioObjectHasProperty            fake_HasProperty
#define AudioObjectGetPropertyData        fake_GetPropertyData
#define AudioObjectGetPropertyDataSize    fake_GetPropertyDataSize
#define AudioObjectSetPropertyData        fake_SetPropertyData
#define AudioObjectIsPropertySettable     fake_IsPropertySettable
#define AudioObjectAddPropertyListener    fake_AddPropertyListener
#define AudioObjectRemovePropertyListener fake_RemovePropertyListener
#define AudioDeviceCreateIOProcID         fake_CreateIOProcID
#define AudioDeviceDestroyIOProcID        fake_DestroyIOProcID
#define AudioDeviceStart                  fake_DeviceStart
#define AudioDeviceStop                   fake_DeviceStop
#define clock_gettime_nsec_np             fake_clock_ns
#define sleep                             fake_sleep
#define usleep                            fake_usleep
#define printf                            fake_printf
#define fflush(f)                         fake_fflush(f)
#define pthread_create                    fake_pthread_create

#ifndef OCA_SOURCE
#define OCA_SOURCE "../output_coreaudio.c"
#endif
#include OCA_SOURCE

#ifndef LMS_STEADY_NS                      // an engine from before A PAUSE LEAVES THE DEVICE ALONE
#define OLD_ENGINE 1
static void (*old_engine_strm)(char cmd, unsigned interval); // the pause differential's: what the new engine does then (em_strm)
void ca_lms_strm(char cmd, unsigned interval) { if (old_engine_strm) old_engine_strm(cmd, interval); }
#else
#define OLD_ENGINE 0
#endif

#undef sleep
#undef usleep
#undef printf
#undef pthread_create
#undef clock_gettime_nsec_np

// ---------------------------------------------------------------------------------------------
// The rest of squeezelite
//
// output.c, buffer.c, output_pack.c and dop.c are linked as they are. What is left here are leaf
// functions of files too big to link (dsd.c, utils.c, slimproto.c), each as small as the original.

extern bool user_rates; // output.c; main.c sets it for -r

void dsd_invert(u32_t *ptr, frames_t frames) { // dsd.c
	while (frames--) {
		*ptr = ~(*ptr);
		++ptr;
		*ptr = ~(*ptr);
		++ptr;
	}
}
void dsd_silence_frames(u32_t *ptr, frames_t frames) { // dsd.c: 10101100 (0x69), DSD's silence
	while (frames--) {
		*ptr++ = 0x69696969;
		*ptr++ = 0x69696969;
	}
}
void wake_controller(void) {}
u32_t gettime_ms(void) { return (u32_t)(fake_clock_ns(CLOCK_UPTIME_RAW) / 1000000); }
const char *logtime(void) { return ""; }

char *next_param(char *src, char c) { // utils.c
	static char *str = NULL;
	char *ptr, *ret;
	if (src) str = src;
	if (str && (ptr = strchr(str, c))) {
		ret = str;
		*ptr = '\0';
		str = ptr + 1;
	} else {
		ret = str;
		str = NULL;
	}
	return ret && ret[0] ? ret : NULL;
}

// the engine's log, kept so a test can count lines
static pthread_mutex_t loglock = PTHREAD_MUTEX_INITIALIZER;
static char logbuf[1 << 16];
static size_t loglen;
void logprint(const char *fmt, ...) {
	char line[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	pthread_mutex_lock(&loglock);
	if (loglen + strlen(line) < sizeof(logbuf)) {
		memcpy(logbuf + loglen, line, strlen(line) + 1);
		loglen += strlen(line);
	}
	pthread_mutex_unlock(&loglock);
	if (getenv("VERBOSE")) fprintf(stderr, "    | %s", line);
}

static unsigned log_count(const char *needle) {
	unsigned n = 0;
	const char *p = logbuf;
	pthread_mutex_lock(&loglock);
	while ((p = strstr(p, needle))) { n++; p += strlen(needle); }
	pthread_mutex_unlock(&loglock);
	return n;
}

// ---------------------------------------------------------------------------------------------
// The fake HAL

#define MAXDEV 4
#define STREAM(id) ((id) + 100)

typedef struct {
	AudioObjectID id;
	bool present;
	const char *uid, *name;
	unsigned channels;
	Float64 rate;
	Float64 rates[8];
	unsigned nrates;
	bool refuse_rate;           // the device refuses a rate change
	unsigned rate_changes;      // times its rate was changed
	pid_t hog;                  // -1, or the process holding it
	unsigned hog_taken;         // times this process took it
	bool volume;                // a settable main-element volume
	bool chan_volume;           // with volume: on channels 1 and 2, no main element (the Melomania P100)
	bool stuck_db;              // its dB property reads db_max at every level (A DB PROPERTY CAN BE STUCK)
	bool curved_conversion;     // the HAL's scalar/dB conversion follows another taper than the dB
	                            // property, agreeing only at the ends (SCALAR TO DB IS NOT THE DB PROPERTY)
	Float32 db, db_min, db_max;
	Float32 step;               // levels move in steps of this many dB (0: exact)
	bool mute_ctl;
	UInt32 mute;
	bool user_muted;            // muted by the user (the Mac's mute key), and not written since
	unsigned vol_writes;        // level and mute writes (VolumeDecibels, VolumeScalar, Mute)
	bool virt_float32;          // the stream's virtual format is 32-bit float
	AudioStreamBasicDescription phys;
	int procs, started;
} fdev;

static fdev devs[MAXDEV];
static int ndev;
static AudioObjectID default_out;
static pthread_mutex_t hal = PTHREAD_MUTEX_INITIALIZER;

static fdev *dev_by_id(AudioObjectID id) {
	for (int i = 0; i < ndev; i++) if (devs[i].id == id || STREAM(devs[i].id) == id) return &devs[i];
	return NULL;
}

static fdev *dev_by_uid(const char *uid) {
	for (int i = ndev - 1; i >= 0; i--) if (!strcmp(devs[i].uid, uid)) return &devs[i];
	return NULL;
}

static fdev *add_dev(const char *uid, const char *name) {
	fdev *d = &devs[ndev];
	memset(d, 0, sizeof(*d));
	d->id = 40 + ndev++;
	d->present = true;
	d->uid = uid;
	d->name = name;
	d->channels = 2;
	d->rate = 44100;
	d->rates[0] = 44100; d->rates[1] = 48000; d->rates[2] = 88200; d->rates[3] = 96000;
	d->rates[4] = 176400;                     // DSD64 as DoP
	d->nrates = 5;
	d->hog = -1;
	d->virt_float32 = true;
	d->db_min = -63.5f;
	d->db_max = 0;
	return d;
}

static fdev *add_speakers(void) {
	fdev *d = add_dev("BuiltInSpeakerDevice", "MacBook Pro Speakers");
	d->volume = true;
	d->db = -20;
	d->mute_ctl = true;
	if (!default_out) default_out = d->id;
	return d;
}

static fdev *add_dac(void) {
	fdev *d = add_dev("AppleUSBAudioEngine:Test:DAC:1", "Test DAC");
	if (!default_out) default_out = d->id;
	return d;
}

static Float32 quantise(const fdev *d, Float32 db) {
	if (db < d->db_min) db = d->db_min;
	if (db > d->db_max) db = d->db_max;
	return d->step ? d->db_min + roundf((db - d->db_min) / d->step) * d->step : db;
}

// --- listeners, called on a HAL thread as the real HAL does

typedef struct {
	bool used;
	AudioObjectID obj;
	AudioObjectPropertySelector sel;
	AudioObjectPropertyListenerProc proc;
	void *ctx;
	int inflight;
} flistener;

static flistener listeners[32];
static pthread_cond_t calls_done = PTHREAD_COND_INITIALIZER;
static bool inflight_on_remove;    // the next Remove finds a call of that listener already running
static unsigned removes_armed, remove_timeouts;

struct batch { int pending; };
struct call { int slot; AudioObjectID obj; AudioObjectPropertySelector sel; struct batch *batch; };

static void *call_listener(void *arg) {
	struct call c = *(struct call *)arg;
	AudioObjectPropertyAddress a = { c.sel, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain };
	free(arg);
	listeners[c.slot].proc(c.obj, 1, &a, listeners[c.slot].ctx);
	pthread_mutex_lock(&hal);
	listeners[c.slot].inflight--;
	if (c.batch) c.batch->pending--;
	pthread_cond_broadcast(&calls_done);
	pthread_mutex_unlock(&hal);
	return NULL;
}

// starts one call of a listener on its own thread, as the HAL's notification thread; hal held
static void start_call(int slot, AudioObjectID obj, AudioObjectPropertySelector sel, struct batch *b) {
	pthread_t t;
	struct call *c = malloc(sizeof(*c));
	*c = (struct call){ slot, obj, sel, b };
	listeners[slot].inflight++;
	if (b) b->pending++;
	pthread_create(&t, NULL, call_listener, c);
	pthread_detach(t);
}

// with hal held, waits until cond is false; false if it gave up after 2 s
#define WAIT_HAL(cond) ({ struct timespec _u; bool _ok = true; clock_gettime(CLOCK_REALTIME, &_u); _u.tv_sec += 2; \
	while (cond) if (pthread_cond_timedwait(&calls_done, &hal, &_u)) { _ok = false; break; } _ok; })

// a property changed: call its listeners and wait for them (bounded, so a stuck one is counted).
// One after another: a device with two channel controls has a listener on each, and macOS
// announces each channel's change on its own (the Melomania P100, probe 2026-10-14), so two calls
// racing each other for one change would be the fake's, not the HAL's.
static unsigned notify_timeouts;
static void notify(AudioObjectID obj, AudioObjectPropertySelector sel) {
	struct batch *b = calloc(1, sizeof(*b)); // left allocated if a call never returns
	bool ok = true;
	pthread_mutex_lock(&hal);
	for (int i = 0; i < 32 && ok; i++) {
		if (!listeners[i].used || listeners[i].obj != obj || listeners[i].sel != sel) continue;
		start_call(i, obj, sel, b);
		ok = WAIT_HAL(b->pending > 0);
	}
	if (ok) free(b);
	else notify_timeouts++;
	pthread_mutex_unlock(&hal);
}

static OSStatus fake_AddPropertyListener(AudioObjectID obj, const AudioObjectPropertyAddress *a,
										 AudioObjectPropertyListenerProc proc, void *ctx) {
	pthread_mutex_lock(&hal);
	for (int i = 0; i < 32; i++) {
		if (!listeners[i].used) {
			listeners[i] = (flistener){ true, obj, a->mSelector, proc, ctx, 0 };
			break;
		}
	}
	pthread_mutex_unlock(&hal);
	return noErr;
}

static OSStatus fake_RemovePropertyListener(AudioObjectID obj, const AudioObjectPropertyAddress *a,
											AudioObjectPropertyListenerProc proc, void *ctx) {
	pthread_mutex_lock(&hal);
	for (int i = 0; i < 32; i++) {
		if (!listeners[i].used || listeners[i].obj != obj || listeners[i].sel != a->mSelector || listeners[i].proc != proc) continue;
		if (inflight_on_remove) {
			// the user pressed a volume key just before: that notification is being delivered now
			inflight_on_remove = false;
			removes_armed++;
			start_call(i, obj, a->mSelector, NULL);
		}
		// as measured: Remove returns only once no call of this listener is running. A call that
		// waits for something the remover holds never returns: a deadlock, counted after 2 s.
		if (!WAIT_HAL(listeners[i].inflight > 0)) remove_timeouts++;
		listeners[i].used = false;
	}
	pthread_mutex_unlock(&hal);
	return noErr;
}

// --- properties

static bool is_sys(AudioObjectID o) { return o == kAudioObjectSystemObject; }

static Boolean fake_HasProperty(AudioObjectID obj, const AudioObjectPropertyAddress *a) {
	fdev *d;
	if (is_sys(obj)) return true;
	if (!(d = dev_by_id(obj)) || !d->present) return false;
	switch (a->mSelector) {
	case kAudioDevicePropertyVolumeScalar:
	case kAudioDevicePropertyVolumeDecibels:
	case kAudioDevicePropertyVolumeRangeDecibels:
	case kAudioDevicePropertyVolumeScalarToDecibels:
	case kAudioDevicePropertyVolumeDecibelsToScalar:
		return d->volume && (d->chan_volume ? a->mElement == 1 || a->mElement == 2 : a->mElement == kAudioObjectPropertyElementMain);
	case kAudioDevicePropertyMute:
		return d->mute_ctl;
	default:
		return true;
	}
}

static OSStatus fake_IsPropertySettable(AudioObjectID obj, const AudioObjectPropertyAddress *a, Boolean *s) {
	*s = false;
	if (!fake_HasProperty(obj, a)) return kAudioHardwareUnknownPropertyError;
	switch (a->mSelector) {
	case kAudioDevicePropertyVolumeScalar:
	case kAudioDevicePropertyVolumeDecibels:
	case kAudioDevicePropertyMute:
	case kAudioDevicePropertyNominalSampleRate:
	case kAudioDevicePropertyHogMode:
	case kAudioStreamPropertyPhysicalFormat:
		*s = true;
	}
	return noErr;
}

static OSStatus fake_GetPropertyDataSize(AudioObjectID obj, const AudioObjectPropertyAddress *a, UInt32 q,
										 const void *qd, UInt32 *size) {
	fdev *d = dev_by_id(obj);
	int n = 0;
	switch (a->mSelector) {
	case kAudioHardwarePropertyDevices:
		for (int i = 0; i < ndev; i++) n += devs[i].present;
		*size = n * sizeof(AudioObjectID);
		return noErr;
	case kAudioDevicePropertyStreamConfiguration:
		if (!d || !d->present) return kAudioHardwareBadObjectError;
		*size = offsetof(AudioBufferList, mBuffers) + sizeof(AudioBuffer);
		return noErr;
	case kAudioDevicePropertyAvailableNominalSampleRates:
		*size = d && d->present ? d->nrates * sizeof(AudioValueRange) : 0;
		return noErr;
	case kAudioDevicePropertyStreams:
		*size = d && d->present ? sizeof(AudioStreamID) : 0;
		return noErr;
	case kAudioStreamPropertyAvailablePhysicalFormats:
		*size = d && d->present ? sizeof(AudioStreamRangedDescription) : 0;
		return noErr;
	}
	return kAudioHardwareUnknownPropertyError;
}

static AudioStreamBasicDescription int32_format(Float64 rate) {
	AudioStreamBasicDescription f = { 0 };
	f.mSampleRate = rate;
	f.mFormatID = kAudioFormatLinearPCM;
	f.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
	f.mBitsPerChannel = 32;
	f.mChannelsPerFrame = 2;
	f.mBytesPerFrame = f.mBytesPerPacket = 8;
	f.mFramesPerPacket = 1;
	return f;
}

#define PUT(type, value) do { if (*size < sizeof(type)) return kAudioHardwareBadPropertySizeError; *(type *)data = (value); *size = sizeof(type); } while (0)

static OSStatus fake_GetPropertyData(AudioObjectID obj, const AudioObjectPropertyAddress *a, UInt32 q, const void *qd,
									 UInt32 *size, void *data) {
	fdev *d = dev_by_id(obj);
	OSStatus st = noErr;
	pthread_mutex_lock(&hal);
	if (is_sys(obj)) {
		if (a->mSelector == kAudioHardwarePropertyDefaultOutputDevice) {
			if (*size >= sizeof(AudioObjectID)) *(AudioObjectID *)data = default_out;
		} else if (a->mSelector == kAudioHardwarePropertyDevices) {
			UInt32 n = 0;
			for (int i = 0; i < ndev && (n + 1) * sizeof(AudioObjectID) <= *size; i++) {
				if (devs[i].present) ((AudioObjectID *)data)[n++] = devs[i].id;
			}
			*size = n * sizeof(AudioObjectID);
		} else {
			st = kAudioHardwareUnknownPropertyError;
		}
		pthread_mutex_unlock(&hal);
		return st;
	}
	if (!d || !d->present) {
		pthread_mutex_unlock(&hal);
		return kAudioHardwareBadObjectError;
	}
	switch (a->mSelector) {
	case kAudioDevicePropertyStreamConfiguration: {
		AudioBufferList *l = data;
		l->mNumberBuffers = 1;
		l->mBuffers[0].mNumberChannels = d->channels;
		break;
	}
	case kAudioDevicePropertyDeviceUID:
	case kAudioObjectPropertyName:
	case kAudioObjectPropertyManufacturer:
		*(CFStringRef *)data = CFStringCreateWithCString(NULL, a->mSelector == kAudioDevicePropertyDeviceUID ? d->uid : d->name,
														 kCFStringEncodingUTF8);
		break;
	case kAudioDevicePropertyAvailableNominalSampleRates:
		for (unsigned i = 0; i < d->nrates; i++) ((AudioValueRange *)data)[i] = (AudioValueRange){ d->rates[i], d->rates[i] };
		*size = d->nrates * sizeof(AudioValueRange);
		break;
	case kAudioDevicePropertyNominalSampleRate: *(Float64 *)data = d->rate; break;
	case kAudioDevicePropertyHogMode: *(pid_t *)data = d->hog; break;
	case kAudioDevicePropertyVolumeDecibels: *(Float32 *)data = d->stuck_db ? d->db_max : d->db; break;
	case kAudioDevicePropertyVolumeScalar: *(Float32 *)data = (d->db - d->db_min) / (d->db_max - d->db_min); break;
	case kAudioDevicePropertyVolumeRangeDecibels: *(AudioValueRange *)data = (AudioValueRange){ d->db_min, d->db_max }; break;
	case kAudioDevicePropertyVolumeScalarToDecibels: {
		Float32 *v = data;
		*v = d->db_min + (d->curved_conversion ? *v * *v : *v) * (d->db_max - d->db_min);
		break;
	}
	case kAudioDevicePropertyVolumeDecibelsToScalar: {
		Float32 *v = data;
		*v = (*v - d->db_min) / (d->db_max - d->db_min);
		if (d->curved_conversion) *v = sqrtf(*v);
		break;
	}
	case kAudioDevicePropertyMute: *(UInt32 *)data = d->mute; break;
	case kAudioDevicePropertyStreams: *(AudioStreamID *)data = STREAM(d->id); break;
	case kAudioDevicePropertyLatency: *(UInt32 *)data = 0; break; // also kAudioStreamPropertyLatency, the same selector
	case kAudioDevicePropertyTransportType: *(UInt32 *)data = kAudioDeviceTransportTypeUSB; break;
	case kAudioStreamPropertyVirtualFormat: {
		AudioStreamBasicDescription f = int32_format(d->rate);
		if (d->virt_float32) f.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
		else f.mBitsPerChannel = 16;
		*(AudioStreamBasicDescription *)data = f;
		break;
	}
	case kAudioStreamPropertyPhysicalFormat: *(AudioStreamBasicDescription *)data = d->phys; break;
	case kAudioStreamPropertyAvailablePhysicalFormats: {
		AudioStreamRangedDescription *r = data;
		r->mFormat = int32_format(0);
		r->mSampleRateRange = (AudioValueRange){ d->rates[0], d->rates[d->nrates - 1] };
		break;
	}
	default:
		st = kAudioHardwareUnknownPropertyError;
	}
	pthread_mutex_unlock(&hal);
	return st;
}

// every call made to a device, and every volume report, in order (the pause tests' differential run)
static char calls[1 << 16];
static size_t ncalls;
static pthread_mutex_t calls_lock = PTHREAD_MUTEX_INITIALIZER;
static void called(const char *fmt, ...) {
	char line[160];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	if (getenv("VERBOSE") && atoi(getenv("VERBOSE")) > 1) fprintf(stderr, "             | %s\n", line);
	pthread_mutex_lock(&calls_lock);
	int n = snprintf(calls + ncalls, sizeof(calls) - ncalls, "%s\n", line);
	if (ncalls + n < sizeof(calls)) ncalls += n;
	pthread_mutex_unlock(&calls_lock);
}

// called once, from inside the next level change on a device, before it lands: lets a test have
// something else happen in the middle of one (another thread's audg, say)
static void (*during_next_level_change)(void);
static float level_being_set;              // as it runs: the dB the device is being given
// how long a device takes to be given a volume or a mute (0: no time). Measured 2026-12-11 on an M3's
// own speakers: 3 to 8 ms, on the thread that then handles LMS's next level (the pause tests)
static unsigned level_takes_ms;
static void level_takes_its_time(void);
// the same, inside the next rate change (a USB DAC relocking, while the open is unlocked)
static void (*during_next_rate_change)(void);

static OSStatus fake_SetPropertyData(AudioObjectID obj, const AudioObjectPropertyAddress *a, UInt32 q, const void *qd,
									 UInt32 size, const void *data) {
	fdev *d = dev_by_id(obj);
	AudioObjectPropertySelector changed = 0;
	OSStatus st = noErr;
	if (is_sys(obj)) return noErr; // the run loop
	if (a->mSelector == kAudioDevicePropertyVolumeDecibels && during_next_level_change) {
		void (*hook)(void) = during_next_level_change;
		during_next_level_change = NULL;
		level_being_set = *(const Float32 *)data;
		hook();
	}
	if (a->mSelector == kAudioDevicePropertyNominalSampleRate && during_next_rate_change) {
		void (*hook)(void) = during_next_rate_change;
		during_next_rate_change = NULL;
		hook();
	}
	pthread_mutex_lock(&hal);
	if (!d || !d->present) {
		pthread_mutex_unlock(&hal);
		return kAudioHardwareBadObjectError;
	}
	switch (a->mSelector) {
	case kAudioDevicePropertyNominalSampleRate:
		if (d->refuse_rate) st = kAudioHardwareIllegalOperationError;
		else if (d->rate != *(const Float64 *)data) { d->rate = *(const Float64 *)data; d->rate_changes++; }
		called("rate %.0f", d->rate);
		break;
	case kAudioDevicePropertyHogMode:
		// the value passed is ignored: free -> this process, this process -> free, another -> unchanged
		if (d->hog == -1) { d->hog = getpid(); d->hog_taken++; }
		else if (d->hog == getpid()) d->hog = -1;
		called("%s", d->hog == -1 ? "let go" : "taken");
		break;
	case kAudioDevicePropertyVolumeDecibels:
		d->db = quantise(d, *(const Float32 *)data);
		called("dB %.3f, at %.3f", *(const Float32 *)data, d->db);
		d->vol_writes++;
		changed = kAudioDevicePropertyVolumeScalar;
		break;
	case kAudioDevicePropertyVolumeScalar:
		d->db = quantise(d, d->db_min + *(const Float32 *)data * (d->db_max - d->db_min));
		called("scalar %.4f, at %.3f", *(const Float32 *)data, d->db);
		d->vol_writes++;
		changed = kAudioDevicePropertyVolumeScalar;
		break;
	case kAudioDevicePropertyMute:
		d->mute = *(const UInt32 *)data;
		d->user_muted = false;
		called("mute %u", d->mute);
		d->vol_writes++;
		changed = kAudioDevicePropertyMute;
		break;
	case kAudioStreamPropertyPhysicalFormat:
		d->phys = *(const AudioStreamBasicDescription *)data;
		break;
	case kAudioDevicePropertyBufferFrameSize:
		break;
	default:
		st = kAudioHardwareUnknownPropertyError;
	}
	pthread_mutex_unlock(&hal);
	if (changed && level_takes_ms) level_takes_its_time();
	if (changed) notify(d->id, changed);
	return st;
}

// called once, from inside the next IOProc creation: the last device call of an open before it
// takes the lock again and records what it opened (a stop that lands here finds the output still
// not open, output.error_opening set)
static void (*during_next_ioproc_create)(void);
static OSStatus fake_CreateIOProcID(AudioObjectID obj, AudioDeviceIOProc proc, void *ctx, AudioDeviceIOProcID *id) {
	fdev *d = dev_by_id(obj);
	if (!d || !d->present) return kAudioHardwareBadObjectError;
	if (during_next_ioproc_create) {
		void (*hook)(void) = during_next_ioproc_create;
		during_next_ioproc_create = NULL;
		hook();
	}
	d->procs++;
	*id = (AudioDeviceIOProcID)proc;
	return noErr;
}
static OSStatus fake_DestroyIOProcID(AudioObjectID obj, AudioDeviceIOProcID id) {
	fdev *d = dev_by_id(obj);
	if (d) d->procs--;
	return noErr;
}
// called once, from inside the next AudioDeviceStart, before the device runs (a USB DAC takes
// ~0.7 s here after a rate change, measured 2026-10-11)
static void (*during_next_start)(void);
static _Atomic unsigned device_starts;    // every start: a new run of the device at one rate
static OSStatus fake_DeviceStart(AudioObjectID obj, AudioDeviceIOProcID id) {
	fdev *d = dev_by_id(obj);
	if (!d || !d->present) return kAudioHardwareBadObjectError;
	if (during_next_start) {
		void (*hook)(void) = during_next_start;
		during_next_start = NULL;
		hook();
	}
	called("started");
	d->started++;
	atomic_fetch_add(&device_starts, 1);
	return noErr;
}
static OSStatus fake_DeviceStop(AudioObjectID obj, AudioDeviceIOProcID id) {
	fdev *d = dev_by_id(obj);
	called("stopped");
	if (d && d->started) d->started--;
	return noErr;
}

// --- the user, pressing volume keys

static void user_set_db(fdev *d, Float32 db) {
	pthread_mutex_lock(&hal);
	d->db = quantise(d, db);
	pthread_mutex_unlock(&hal);
	notify(d->id, kAudioDevicePropertyVolumeScalar);
}

static void user_set_mute(fdev *d, UInt32 m) {
	pthread_mutex_lock(&hal);
	d->mute = m;
	d->user_muted = m != 0;
	pthread_mutex_unlock(&hal);
	notify(d->id, kAudioDevicePropertyMute);
}

// --- clock, sleeps, stdout, threads

static _Atomic uint64_t clock_offset;
static uint64_t clock_stopped;             // the pause tests: the time it was stopped at; advance_ms moves it on
// a test's hook, run once by the next clock read on the thread that armed it, after the time is
// read: what lands between the engine reading the time and its next step
typedef void (*clock_hook_fn)(void);
static _Atomic(clock_hook_fn) during_next_clock_read;
static pthread_t clock_hook_thread;
static uint64_t fake_clock_ns(clockid_t c) {
	uint64_t now = (clock_stopped ? clock_stopped : clock_gettime_nsec_np(CLOCK_UPTIME_RAW)) + atomic_load(&clock_offset);
	clock_hook_fn hook = atomic_load(&during_next_clock_read);
	if (hook && pthread_equal(pthread_self(), clock_hook_thread) &&
		atomic_compare_exchange_strong(&during_next_clock_read, &hook, NULL)) hook();
	return now;
}
static void advance_ms(unsigned ms) { atomic_fetch_add(&clock_offset, (uint64_t)ms * 1000000); }
static uint64_t vt;                        // the pause tests' clock, ms: LMS's, and the engine's with it
static void level_takes_its_time(void) {
	vt += level_takes_ms;
	advance_ms(level_takes_ms);
}

// the engine's sleeps are recorded, and taken 500 times faster
static pthread_mutex_t sleeplock = PTHREAD_MUTEX_INITIALIZER;
static unsigned sleeps[256], nsleeps;
static unsigned sleep_us_per_s = 2000;
static unsigned fake_sleep(unsigned s) {
	pthread_mutex_lock(&sleeplock);
	if (nsleeps < 256) sleeps[nsleeps++] = s;
	pthread_mutex_unlock(&sleeplock);
	usleep(s * sleep_us_per_s);
	return 0;
}
// short sleeps 50 times faster, unless a test needs real ones; the monitor's looks for a play's
// first track rate (TRACK_WAIT_US) are counted
static unsigned usleep_div = 50;
static _Atomic unsigned track_waits;
// The matrix gates the monitor: its looks for the output coming on (OFF_POLL_US) and for the
// play's first track (TRACK_WAIT_US) each wait for the test's monitor_step(), so a stop or a new
// album lands at an exact point of its work. (set_rate's 10 ms looks never sleep here: the fake
// HAL's rate changes land at once.)
static bool gate_monitor;
static pthread_mutex_t gate_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gate_cond = PTHREAD_COND_INITIALIZER;
static unsigned gate_grants, gate_parks;
static bool gate_parked;
static int fake_usleep(useconds_t us) {
	if (us == TRACK_WAIT_US) atomic_fetch_add(&track_waits, 1);
	if (gate_monitor && (us == OFF_POLL_US || us == TRACK_WAIT_US)) {
		pthread_mutex_lock(&gate_lock);
		gate_parked = true;
		gate_parks++;
		pthread_cond_broadcast(&gate_cond);
		while (!gate_grants) pthread_cond_wait(&gate_cond, &gate_lock);
		gate_grants--;
		gate_parked = false;
		pthread_mutex_unlock(&gate_lock);
		return 0;
	}
	return usleep(us / usleep_div + 1);
}

// the engine's stdout lines, which the agent reads
static pthread_mutex_t outlock = PTHREAD_MUTEX_INITIALIZER;
static char reports[16][96];
static unsigned nreports;
static char formats[16][96];                 // lyrionplay:format lines (ca_report_format)
static unsigned nformats;
// stdout is a pipe to the agent, so a line the engine does not flush stays in the buffer until it
// fills or the engine exits (measured 2026-10-12: a line reached a pipe's reader after 3.3 s, the
// writer's whole life, against 0.04 s flushed). unflushed: lines since the last flush of stdout;
// flushed_late: lines printed while an earlier one was still unflushed (/code-review 2026-10-12 (5))
static unsigned unflushed, flushed_late;
static int fake_printf(const char *fmt, ...) {
	char line[256];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	pthread_mutex_lock(&outlock);
	line[strcspn(line, "\n")] = 0;
	if (!strncmp(line, "lyrionplay:volume", 17) && nreports < 16) {
		strncpy(reports[nreports++], line, sizeof(reports[0]) - 1);
	}
	if (!strncmp(line, "lyrionplay:format", 17) && nformats < 16) {
		strncpy(formats[nformats++], line, sizeof(formats[0]) - 1);
	}
	if (!strncmp(line, "lyrionplay:", 11) && unflushed++) flushed_late++;
	pthread_mutex_unlock(&outlock);
	return n;
}
static int fake_fflush(FILE *f) {
	if (f == stdout) {
		pthread_mutex_lock(&outlock);
		unflushed = 0;
		pthread_mutex_unlock(&outlock);
	}
	return (fflush)(f);                       // the real one: a macro name not followed by ( is not expanded
}
// every line said so far reached the agent
#define CHECK_FLUSHED() CHECK(!unflushed && !flushed_late, "stdout not flushed: %u line(s) still in its buffer, %u " \
	"more found there by the next line", unflushed, flushed_late)
// the last line captured, for a failure message: CHECK does not stop the test, so a message must
// not index [n - 1] with nothing captured (unsigned, it wraps and the test crashed instead of
// saying what failed; /code-review 2026-10-12 (3), finding 3)
static const char *last_report(void) { return nreports ? reports[nreports - 1] : "(none)"; }
static const char *last_format(void) { return nformats ? formats[nformats - 1] : "(none)"; }

static _Atomic int live_threads;
struct trampoline { void *(*fn)(void *); void *arg; };
static void *run_counted(void *p) {
	struct trampoline t = *(struct trampoline *)p;
	void *r;
	free(p);
	r = t.fn(t.arg);
	atomic_fetch_sub(&live_threads, 1);
	return r;
}
static int fake_pthread_create(pthread_t *th, const pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
	struct trampoline *t = malloc(sizeof(*t));
	int r;
	*t = (struct trampoline){ fn, arg };
	atomic_fetch_add(&live_threads, 1);
	if ((r = pthread_create(th, attr, run_counted, t))) atomic_fetch_sub(&live_threads, 1);
	return r;
}

// ---------------------------------------------------------------------------------------------
// Helpers for the tests

static int failed;
#define CHECK(cond, ...) do { if (!(cond)) { failed = 1; fprintf(stderr, "    FAILED %s:%d: ", __FILE__, __LINE__); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)

// waits up to 3 s of real time for a condition the engine's threads bring about
#define WAIT_FOR(cond) do { for (int _i = 0; _i < 300 && !(cond); _i++) usleep(10000); } while (0)

static unsigned gain_for_db(float db) { return (unsigned)lrint(65536.0 * pow(10.0, db / 20.0)); }

static void advance_us(uint64_t us) { atomic_fetch_add(&clock_offset, us * 1000); }

// --- the engine, started and stopped as main.c does

#define IDLE_MS 30000                     // -C 30: main.c passes it in ms
static unsigned start_rate_delay;         // -r …:<ms>, "Silence on a rate change"

// every write_cb call passes through here: calls are counted, and the delay's silence (pause
// frames, OUTPUT_PAUSE_FRAMES) is added up in seconds at the device's rate
static int (*engine_write)(frames_t, bool, s32_t, s32_t, u8_t, s32_t, s32_t, s32_t **);
static unsigned write_calls;
static double silence_s, tick_pause_s;
static int counting_write(frames_t f, bool silence, s32_t gl, s32_t gr, u8_t flags, s32_t ci, s32_t co, s32_t **cp) {
	int w = engine_write(f, silence, gl, gr, flags, ci, co, cp);
	write_calls++;
	if (silence && w > 0 && output.state == OUTPUT_PAUSE_FRAMES) {
		silence_s += (double)w / ca.rate;
		tick_pause_s += (double)w / ca.rate;
	}
	return w;
}

// As main.c: the agent passes -r (the device's rates and the delay) only with a rate delay, and -r
// sets user_rates; without it output_init_common asks the device (test_open), and exits if it is
// absent, so a test that starts with the device away passes the rates as -r would. The level is
// unity, as after LMS's first audg at 100%: until one comes it is 0 (memset).
static bool start_idle;
static void start(const char *uid, const char *params, unsigned idle, bool hw, bool linear) {
	static char p[32];
	static unsigned rates[MAX_SUPPORTED_SAMPLERATES];
	fdev *d = dev_by_uid(uid);
	strncpy(p, params, sizeof(p) - 1);
	memset(rates, 0, sizeof(rates));
	if (d && (start_rate_delay || !d->present)) {
		unsigned n = 0, last = UINT_MAX;
		while (n < MAX_SUPPORTED_SAMPLERATES) {   // sorted down, as main.c sorts -r's list
			unsigned best = 0;
			for (unsigned i = 0; i < d->nrates; i++) {
				if ((unsigned)d->rates[i] < last && (unsigned)d->rates[i] > best) best = (unsigned)d->rates[i];
			}
			if (!best) break;
			rates[n++] = last = best;
		}
		user_rates = true;
	}
	output_init_coreaudio(lINFO, uid, OUTPUTBUF_SIZE, p, rates, start_rate_delay, idle, hw, linear);
	// the tests from before A PAUSE LEAVES THE DEVICE ALONE send LMS's levels as for a player that
	// plays; the pause tests start as the engine does, with nothing streamed (start_idle)
	if (!start_idle) ca_lms_strm('s', 0);
	LOCK;
	output.gainL = output.gainR = FIXED_ONE;
	engine_write = output.write_cb;
	output.write_cb = counting_write;
	UNLOCK;
}

static void reopen(void) {
	LOCK;
	_ca_open();
	UNLOCK;
}

static void stop(void) {
	pthread_mutex_lock(&gate_lock);          // a gated monitor is let go, so it can see the close
	gate_monitor = false;
	gate_grants += 1000;
	pthread_cond_broadcast(&gate_cond);
	pthread_mutex_unlock(&gate_lock);
	output_close_coreaudio();
	WAIT_FOR(atomic_load(&live_threads) == 0);
}

static bool device_open(void) {
	bool open;
	LOCK;
	open = ca.dev != kAudioObjectUnknown && ca.procid;
	UNLOCK;
	return open;
}

// one IOProc call, as the HAL makes it: io_frames frames; io_samples holds what it handed the device
#define IO_MAX 4096
static float io_samples[2 * IO_MAX];
static unsigned io_frames = 512;
static void run_ioproc(void) {
	AudioBufferList list = { 1, { { 2, io_frames * 2 * sizeof(float), io_samples } } };
	AudioTimeStamp now = { 0 }, out = { 0 };
	ioproc(ca.dev, &now, NULL, NULL, &list, &out, NULL);
}

// --- the decoder. Every decoder sets the next track's rate and format and track_start (writep)
// under the lock before it writes the track's first frames (flac.c, pcm.c, dsd.c, ...). Each frame
// carries its track and position, so what reached the device says what played where:
//   PCM  (0x10 + track) << 24 | position << 8     24 significant bits: exact through the Float32
//   DoP  (0x30 + track) << 16 | position << 8     the DSD bytes; update_dop puts the marker on top
#define MAXTRK 12
static struct {
	unsigned rate;
	dsd_format fmt;
	u8_t *start;
	unsigned written, target, played, misorder, start_tick, first_tick;
	bool started, flushed;
} trk[MAXTRK + 1];
static unsigned ntrk, dec_track;
static bool decoder_done;                 // the stream has ended: the decoder has written all of it

static s32_t music_frame(unsigned t, unsigned pos) {
	return trk[t].fmt == PCM ? (s32_t)((0x10u + t) << 24 | (pos & 0xFFFF) << 8) : (s32_t)((0x30u + t) << 16 | (pos & 0xFF) << 8);
}

// n more frames of the decoder's track. Called locked.
static void _decoder_writes(unsigned n) {
	while (n-- && _buf_space(outputbuf) >= BYTES_PER_FRAME) {
		s32_t *f = (s32_t *)outputbuf->writep;
		f[0] = f[1] = music_frame(dec_track, trk[dec_track].written++);
		_buf_inc_writep(outputbuf, BYTES_PER_FRAME);
	}
}

// the decoder finds a track at `rate` in `fmt`, whose start is the next frame, and writes n frames
// of it. Called locked.
static unsigned _decoder_starts(unsigned rate, dsd_format fmt, unsigned n) {
	unsigned t = ntrk < MAXTRK ? ++ntrk : ntrk;
	memset(&trk[t], 0, sizeof(trk[t]));
	trk[t].rate = rate;
	trk[t].fmt = fmt;
	trk[t].start = outputbuf->writep;
	trk[t].target = n;                     // all of it now; a slow stream raises it and writes on
	output.next_sample_rate = rate;
	output.next_fmt = fmt;
	output.track_start = outputbuf->writep;
	dec_track = t;
	_decoder_writes(n);
	return t;
}

// the track's first frame, at `rate`, in the format the test set (output.next_fmt). Called locked.
static void _decoder_finds(unsigned rate) {
	_decoder_starts(rate, output.next_fmt, 1);
}

// the track whose start a track_start pointer is: the last one written there
static unsigned track_at(u8_t *p) {
	for (unsigned t = ntrk; t > 0; t--) if (trk[t].start == p) return t;
	return 0;
}

// --- LMS's commands and slimproto's loop, as slimproto.c runs them

// strm q (slimproto.c:288): a stop, and the first step of every new stream. What the decoder had
// written and the device not played is gone.
static unsigned nticks;                    // IOProc calls so far (the recorder, below)
static unsigned flush_ticks[64], nflush;   // the IOProc call each strm q came before
static void strm_q(void) {
	if (nflush < 64) flush_ticks[nflush++] = nticks;
	output_flush();
	LOCK;
	for (unsigned t = 1; t <= ntrk; t++) if (trk[t].played < trk[t].target) trk[t].flushed = true;
	UNLOCK;
	decoder_done = true;
	ca_lms_strm('q', 0);                  // process_strm
}

// strm s (slimproto.c:344-395, its part for the output); threshold in tenths of a second
static void strm_s(unsigned threshold) {
	ca_lms_strm('s', 0);
	LOCK;
	output.threshold = threshold;
	output.next_replay_gain = 0;
	output.fade_mode = FADE_NONE;
	output.invert = false;
	output.channels = 0;
	UNLOCK;
	decoder_done = false;
}

// once decoding runs with autostart 1, a stopped or off output buffers (slimproto.c:676-684, 723)
static void start_output(void) {
	LOCK;
	if (output.state == OUTPUT_STOPPED || output.state == OUTPUT_OFF) output.state = OUTPUT_BUFFER;
	UNLOCK;
}

// strm p with no interval: pause (slimproto.c:306-318)
static void strm_p(void) {
	LOCK;
	output.pause_frames = 0;
	if (output.state != OUTPUT_OFF) {
		output.state = OUTPUT_STOPPED;
		output.stop_time = gettime_ms();
	}
	UNLOCK;
	ca_lms_strm('p', 0);
}

// strm u: unpause, at once or at a time (a synced start) (slimproto.c:332-339)
static void strm_u(u32_t jiffies) {
	LOCK;
	output.state = jiffies ? OUTPUT_START_AT : OUTPUT_RUNNING;
	output.start_at = jiffies;
	UNLOCK;
	ca_lms_strm('u', 0);
}

// one turn of slimproto's loop for the output (slimproto.c:716-743): the reopen the IOProc asked
// for, the end of the music (the underrun once the stream has ended), the idle timeout
static void controller(void) {
	u32_t now = gettime_ms();
	LOCK;
	if (output.ca_reopen) {
		output.ca_reopen = false;
		_ca_open();
	}
	if (output.state == OUTPUT_RUNNING && !_buf_used(outputbuf) && decoder_done) {
		output.state = OUTPUT_STOPPED;
		output.stop_time = now;
	}
	if (output.state == OUTPUT_STOPPED && output.idle_to && now - output.stop_time > output.idle_to) {
		output.state = OUTPUT_OFF;
	}
	UNLOCK;
}

// --- what the device got: every frame of every IOProc call, classified

enum kind { K_ZERO, K_DOPSIL, K_PCM, K_DOP, K_JUNK };
static const char *kind_name[] = { "zeros", "DoP silence", "PCM music", "DoP music", "junk" };
struct seg {
	unsigned tick, run, rate, track, frames;
	enum kind kind;
	bool tail;                             // left zero by the IOProc (after it stopped taking frames)
	u32_t hash;                            // FNV-1a of every sample's bits, for write_sig
};
struct tickinfo {
	unsigned run, rate;
	unsigned pend;                         // the track whose start was the next frame, at this rate
	unsigned started;                      // the track whose start output.c took in this call
	double pause_s;                        // the delay's silence in this call
	bool reopen;                           // the IOProc asked for a reopen
	bool after_close;                      // the device was closed since the previous call (the monitor opened it)
	bool off;                              // the output was off (the call before an idle release's close)
};
#define MAXSEG 200000
#define MAXTICK 100000
static struct seg *segs;
static struct tickinfo *ticks;
static unsigned nsegs, nticks;

static u32_t fnv(u32_t h, float l, float r) {
	u32_t b[2];
	memcpy(b, &l, 4);
	memcpy(b + 1, &r, 4);
	for (unsigned i = 0; i < 8; i++) h = (h ^ ((const unsigned char *)b)[i]) * 16777619u;
	return h;
}

static enum kind classify(float l, float r, unsigned *track, unsigned *pos) {
	s32_t s = (s32_t)lrint((double)l * 2147483648.0), sr = (s32_t)lrint((double)r * 2147483648.0);
	u32_t u = (u32_t)s, top = u >> 24, mid = (u >> 16) & 0xFF, low = (u >> 8) & 0xFF;
	if (s != sr || (u & 0xFF)) return K_JUNK;
	if (!s) return K_ZERO;
	if (top == 0x05 || top == 0xFA) {
		if (mid == 0x69 && low == 0x69) return K_DOPSIL;
		if (mid > 0x30 && mid <= 0x30 + MAXTRK) {
			*track = mid - 0x30;
			*pos = low;
			return K_DOP;
		}
		return K_JUNK;
	}
	if (top > 0x10 && top <= 0x10 + MAXTRK) {
		*track = top - 0x10;
		*pos = (u >> 8) & 0xFFFF;
		return K_PCM;
	}
	return K_JUNK;
}

static void record(void) {
	unsigned run = atomic_load(&device_starts);
	if (!segs) {
		segs = calloc(MAXSEG, sizeof(*segs));
		ticks = calloc(MAXTICK, sizeof(*ticks));
	}
	for (unsigned i = 0; i < io_frames; i++) {
		unsigned t = 0, pos = 0;
		bool tail = i >= io_pos;
		enum kind k = classify(io_samples[2 * i], io_samples[2 * i + 1], &t, &pos);
		struct seg *last = nsegs ? &segs[nsegs - 1] : NULL;
		if (k == K_PCM || k == K_DOP) {
			if (pos != (trk[t].played & (trk[t].fmt == PCM ? 0xFFFF : 0xFF))) trk[t].misorder++;
			if (!trk[t].played) trk[t].first_tick = nticks;
			trk[t].played++;
		}
		if (last && last->tick == nticks && last->kind == k && last->track == t && last->tail == tail) {
			last->frames++;
			last->hash = fnv(last->hash, io_samples[2 * i], io_samples[2 * i + 1]);
		} else if (nsegs < MAXSEG) {
			segs[nsegs++] = (struct seg){ nticks, run, ca.rate, t, 1, k, tail,
										  fnv(2166136261u, io_samples[2 * i], io_samples[2 * i + 1]) };
		}
	}
}

// one IOProc call while the device runs (or 10 ms while it is closed), then slimproto's loop. The
// clock moves on by the call's length.
static bool closed_since_tick;
static void tick(void) {
	struct tickinfo ti = { 0 };
	bool open;
	u8_t *ts;
	LOCK;
	open = ca.dev != kAudioObjectUnknown && ca.procid;
	ts = output.track_start;
	if (open && ts && ts == outputbuf->readp && _buf_used(outputbuf) && output.next_sample_rate == ca.rate) {
		ti.pend = track_at(ts);
	}
	ti.off = output.state == OUTPUT_OFF;
	UNLOCK;
	if (open) {
		unsigned rate = ca.rate;
		tick_pause_s = 0;
		run_ioproc();
		LOCK;
		if (ts && !output.track_start && (ti.started = track_at(ts))) {
			trk[ti.started].started = true;
			trk[ti.started].start_tick = nticks;
		}
		ti.reopen = output.ca_reopen;
		ti.run = atomic_load(&device_starts);
		ti.rate = rate;
		ti.pause_s = tick_pause_s;
		ti.after_close = closed_since_tick;
		closed_since_tick = false;
		UNLOCK;
		record();
		if (nticks < MAXTICK) ticks[nticks] = ti;
		nticks++;
		advance_us((uint64_t)io_frames * 1000000 / rate);
	} else {
		closed_since_tick = true;
		advance_ms(10);
	}
	controller();
	if (!device_open()) closed_since_tick = true; // the reopen for the output going off closed it
}

// --- the gated monitor (the matrix)

// waits until the gated monitor is parked in a look, or there is none; called with gate_lock held
static void _monitor_settle(void) {
	for (int i = 0; i < 2000 && !gate_parked && atomic_load(&live_threads) > 0; i++) {
		struct timespec t;
		clock_gettime(CLOCK_REALTIME, &t);
		t.tv_nsec += 1000000;
		if (t.tv_nsec >= 1000000000) {
			t.tv_sec++;
			t.tv_nsec -= 1000000000;
		}
		pthread_cond_timedwait(&gate_cond, &gate_lock, &t);
	}
}
static void monitor_settle(void) {
	pthread_mutex_lock(&gate_lock);
	_monitor_settle();
	pthread_mutex_unlock(&gate_lock);
}

// lets the parked monitor finish its look and go on until it parks again or is gone (it opened,
// or failed and handed over to a new monitor, which parks); false if none was parked
static bool monitor_step(void) {
	bool ok;
	pthread_mutex_lock(&gate_lock);
	_monitor_settle();
	if ((ok = gate_parked)) {
		unsigned parks = gate_parks;
		gate_grants++;
		pthread_cond_broadcast(&gate_cond);
		for (int i = 0; i < 2000 && gate_parks == parks && atomic_load(&live_threads) > 0; i++) {
			struct timespec t;
			clock_gettime(CLOCK_REALTIME, &t);
			t.tv_nsec += 1000000;
			if (t.tv_nsec >= 1000000000) {
				t.tv_sec++;
				t.tv_nsec -= 1000000000;
			}
			pthread_cond_timedwait(&gate_cond, &gate_lock, &t);
		}
		_monitor_settle();
	}
	pthread_mutex_unlock(&gate_lock);
	return ok;
}

static output_state output_state_now(void) {
	output_state s;
	LOCK;
	s = output.state;
	UNLOCK;
	return s;
}

// the device closed and the output on: the monitor opens it (stepped through, if gated)
static void open_device(void) {
	if (gate_monitor) {
		for (int i = 0; i < 40 && !device_open() && output_state_now() != OUTPUT_OFF; i++) {
			if (!monitor_step()) break;
		}
	} else {
		WAIT_FOR(device_open() || output_state_now() == OUTPUT_OFF);
	}
}

// --- playing tracks the way LMS does

// a play as slimproto starts it: strm q, strm s, then the output comes on to buffer; the decoder
// first, or not yet. A 2 s threshold, so the one frame the decoder writes keeps it buffering.
static void play_from_idle_fmt(unsigned rate, dsd_format fmt, bool decoder_first) {
	strm_q();
	strm_s(20);
	if (decoder_first) {
		LOCK;
		_decoder_starts(rate, fmt, 1);
		UNLOCK;
	}
	start_output();
}
static void play_from_idle(unsigned rate, bool decoder_first) {
	play_from_idle_fmt(rate, output.next_fmt, decoder_first);
}

// plays a whole track (frames of it), from wherever the engine is, the way LMS starts one, to the
// underrun at the stream's end: the output is then stopped, the device still open. Threshold 0:
// output.c starts on the first frame (with 1, a track shorter than 0.1 s would buffer for ever).
static unsigned play_track(unsigned rate, dsd_format fmt, unsigned frames) {
	unsigned t;
	strm_q();
	strm_s(0);
	LOCK;
	t = _decoder_starts(rate, fmt, frames);
	UNLOCK;
	decoder_done = true;
	start_output();
	for (int i = 0; i < 20000 && (trk[t].played < trk[t].written || output_state_now() != OUTPUT_STOPPED); i++) {
		if (!device_open()) open_device();
		tick();
	}
	return t;
}

// the idle timeout: the output goes off, the IOProc asks for the reopen that closes the device, and
// a monitor waits for the output to come on again
static void idle_release(void) {
	advance_ms(output.idle_to + 1000);
	controller();
	for (int i = 0; i < 4 && device_open(); i++) tick();
	if (gate_monitor) monitor_settle();
}

static unsigned nreports_now(void) {
	unsigned n;
	pthread_mutex_lock(&outlock);
	n = nreports;
	pthread_mutex_unlock(&outlock);
	return n;
}

// ---------------------------------------------------------------------------------------------
// The tests

// LYRIONPLAY review 2026-10-10, finding 2: vrec.lock was held across RemovePropertyListener, and
// the listener takes vrec.lock, so a volume key pressed as the engine exits deadlocked.
static void listener_removed_at_exit_while_a_call_is_running(void) {
	add_speakers();
	start("BuiltInSpeakerDevice", "0:0", 0, true, false);
	inflight_on_remove = true;
	stop();
	CHECK(removes_armed == 1, "the remove with a call in flight never happened (%u)", removes_armed);
	CHECK(remove_timeouts == 0, "RemovePropertyListener waited %u time(s) for a listener blocked on vrec.lock", remove_timeouts);
}

// the same lock order when the volume moves to another device ID (the device re-enumerated)
static void listener_moved_to_a_new_device_while_a_call_is_running(void) {
	fdev *a = add_speakers(), *b;
	start("BuiltInSpeakerDevice", "0:0", 0, true, false);
	a->present = false;
	b = add_speakers(); // same UID, new ID
	default_out = b->id;
	inflight_on_remove = true;
	reopen();                              // the new engine watches the new device here,
	set_volume(gain_for_db(-30), gain_for_db(-30));      // the old one only here
	CHECK(removes_armed == 1, "the old device's listeners were never removed (%u)", removes_armed);
	CHECK(remove_timeouts == 0, "RemovePropertyListener waited %u time(s) for a listener blocked on vrec.lock", remove_timeouts);
	stop();
}

// finding 3: a rate the device refuses left it held exclusively, locking other apps out while
// nothing played
static void refused_rate_gives_exclusive_access_back(void) {
	fdev *d = add_dac();
	d->rate = 48000;
	d->refuse_rate = true;
	sleep_us_per_s = 1000000;                // real seconds: the monitor's first retry comes after the checks
	start(d->uid, "0:1", 0, false, false);  // stopped, 44.1 kHz wanted
	CHECK(d->hog_taken >= 1, "control: exclusive access was never taken (%u)", d->hog_taken);
	CHECK(d->hog == -1, "still held exclusively by pid %d after the open failed", d->hog);
	CHECK(d->started == 0, "control: nothing should be running");
	stop();
}

// finding 3, and the review of its fix: a device held by another app (Audirvana, Roon) must start
// playing within 5 s of being let go. The first fix backed off to 30 s, which this test's older
// form could not see: it checked the waits chosen, with time running 500 times faster.
static void busy_device_plays_within_5s_of_being_let_go(void) {
	fdev *d = add_dac();
	d->hog = 4242; // another app's exclusive access
	start(d->uid, "0:1", 0, false, false);
	WAIT_FOR(nsleeps >= 12);
	unsigned want[] = { 2, 4, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5 };
	for (unsigned i = 0; i < 12; i++) CHECK(sleeps[i] == want[i], "retry %u waited %u s, not %u", i + 1, sleeps[i], want[i]);
	// the other app lets go: at most one more wait, of at most 5 s, before it opens
	pthread_mutex_lock(&sleeplock);
	unsigned before = nsleeps;
	pthread_mutex_lock(&hal);
	d->hog = -1;
	pthread_mutex_unlock(&hal);
	pthread_mutex_unlock(&sleeplock);
	WAIT_FOR(d->started == 1);
	CHECK(d->started == 1, "not opened once the other app let go");
	CHECK(nsleeps - before <= 1, "%u waits after it was let go, not 1", nsleeps - before);
	for (unsigned i = 0; i < nsleeps; i++) CHECK(sleeps[i] <= 5, "a %u s wait (wait %u)", sleeps[i], i + 1);
	CHECK(d->hog == getpid(), "not exclusive after the retry (owner %d)", d->hog);
	stop();
}

// finding 3: the reason a device will not open was logged on every try, several MB a day; it is
// logged on the first three tries and then every 60th (5 minutes at 5 s)
static void busy_device_says_why_at_first_then_every_5_minutes(void) {
	fdev *d = add_dac();
	d->hog = 4242;
	start(d->uid, "0:1", 0, false, false);
	WAIT_FOR(nsleeps >= 70); // 70 or so tries: the 1st, 2nd, 3rd and 61st speak
	unsigned held = log_count("held exclusively by another process"), retrying = log_count("retrying ");
	CHECK(nsleeps >= 70, "only %u tries", nsleeps);
	CHECK(held == 4, "the reason logged %u times in %u tries, not 4", held, nsleeps);
	CHECK(retrying == 3, "'retrying' logged %u times, not 3", retrying);
	stop();
}

// control for the above: a device that is missing is still looked for every 2 s
static void missing_device_is_looked_for_every_2s(void) {
	fdev *d = add_dac();
	d->present = false;
	start(d->uid, "0:1", 0, false, false);
	WAIT_FOR(nsleeps >= 4);
	for (unsigned i = 0; i < 4; i++) CHECK(sleeps[i] == 2, "look %u waited %u s, not 2", i + 1, sleeps[i]);
	d->present = true;
	WAIT_FOR(d->started == 1);
	CHECK(d->started == 1, "not opened when it came back");
	stop();
}

// finding 7: with -V, LMS's level was lost if it arrived while the device was absent at init
static void lms_level_reaches_a_device_absent_at_init(void) {
	fdev *d = add_speakers();
	d->present = false;
	start(d->uid, "0:0", 0, true, false);
	set_volume(gain_for_db(-30), gain_for_db(-30));         // a track starts while the device is away
	CHECK(fabsf(d->db - -20) < 0.01f, "control: the device was changed while absent (%.2f)", d->db);
	d->present = true;
	WAIT_FOR(d->started == 1);
	WAIT_FOR(fabsf(d->db - -30) < 0.05f);
	CHECK(fabsf(d->db - -30) < 0.05f, "LMS's -30 dB never reached the device (%.2f dB)", d->db);
	stop();
}

// finding 7, second half: a device absent at init was never watched, so the Mac's volume keys
// did not reach LMS until a track started
static void device_absent_at_init_is_watched_once_open(void) {
	fdev *d = add_speakers();
	d->present = false;
	start(d->uid, "0:0", 0, true, false);
	d->present = true;
	WAIT_FOR(d->started == 1);
	user_set_db(d, -35);
	WAIT_FOR(nreports_now() >= 1);
	CHECK(nreports_now() == 1, "%u reports of the volume key, not 1", nreports_now());
	stop();
}

// review of finding 7's fix: with no device open, a level is left pending for _ca_open, so the
// monitor opening the device and set_volume can apply at once. On a resume after the idle
// release LMS fades in, an audg every 50 ms (RESUME IS ONE AUDG): a newer level landing during
// the monitor's apply must still be the one the device ends at.
static _Atomic bool newer_done;
static void *newer_audg(void *arg) {
	set_volume(gain_for_db(-20), gain_for_db(-20));
	atomic_store(&newer_done, true);
	return NULL;
}
static void newer_audg_lands_meanwhile(void) {
	pthread_t t;
	pthread_create(&t, NULL, newer_audg, NULL);
	pthread_detach(t);
	usleep(100000); // unserialised, the newer level lands now, before this older one
}
static void newer_level_wins_over_one_being_applied(void) {
	fdev *d = add_speakers();
	d->present = false;
	sleep_us_per_s = 1000000;                 // the engine's own monitor stays out of the way
	start(d->uid, "0:0", 0, true, false);
	set_volume(gain_for_db(-30), gain_for_db(-30)); // pending: the device is away
	d->present = true;
	during_next_level_change = newer_audg_lands_meanwhile;
	reopen();                                 // as the monitor: puts the pending -30 dB on
	WAIT_FOR(atomic_load(&newer_done));
	CHECK(atomic_load(&newer_done), "the newer audg never finished");
	CHECK(fabsf(d->db - -20) < 0.05f, "the device ended at %.2f dB, not the newer -20 dB", d->db);
	stop();
}

// findings 5 and 6: each report says what the engine knows of LMS's volume, so the agent asks
// LMS only when it must: -1 before any audg (fixed or not is unknown), 1 a level, 0 silence
static void reports_carry_lms_state(void) {
	fdev *d = add_speakers();
	start(d->uid, "0:0", 0, true, false);
	user_set_db(d, -30);
	set_volume(gain_for_db(-25), gain_for_db(-25));
	advance_ms(600);                          // past the settle window
	user_set_db(d, -40);
	set_volume(0, 0);                         // LMS muted
	advance_ms(600);
	user_set_mute(d, 0);
	user_set_db(d, -45);
	CHECK(nreports >= 3, "%u reports, not 3 or more", nreports);
	CHECK(nreports >= 1 && !strcmp(reports[0], "lyrionplay:volume -30.00 0 -1 1"), "before any audg: '%s'", reports[0]);
	CHECK(nreports >= 2 && !strcmp(reports[1], "lyrionplay:volume -40.00 0 1 1"), "after a level: '%s'", reports[1]);
	CHECK(nreports >= 3 && !strcmp(reports[nreports - 1], "lyrionplay:volume -45.00 0 0 1"), "after LMS muted: '%s'",
		  last_report());
	stop();
}

// pins FIXED VOLUME LEAVES THE DEVICE ALONE: no level put on the device, nothing reported
static void fixed_volume_leaves_the_device_alone(void) {
	fdev *d = add_speakers();
	start(d->uid, "0:0", 0, true, false);
	output.volume_fixed = true;
	set_volume(FIXED_ONE, FIXED_ONE);
	CHECK(fabsf(d->db - -20) < 0.01f, "the device moved to %.2f dB under fixed volume", d->db);
	advance_ms(600);
	user_set_db(d, -33);
	CHECK(nreports == 0, "%u reports under fixed volume", nreports);
	stop();
}

// FIXED HOLDS THE LMS VOLUME: in Fixed (-a <f>:<e>:1) LMS's level never reaches the samples, whatever
// its adjust says. An audg with adjust 1 comes after an engine start before the agent sets LMS to
// fixed, while the agent cannot reach LMS, or after a change in Material. Full scale from init, not
// silence until LMS's first audg (started here without start(), which sets full scale itself).
static void fixed_ignores_lms_level(void) {
	static char p[] = "0:0:1";
	static unsigned rates[MAX_SUPPORTED_SAMPLERATES];
	fdev *d = add_dac();
	output_init_coreaudio(lINFO, d->uid, OUTPUTBUF_SIZE, p, rates, 0, 0, false, false);
	CHECK(output.gainL == FIXED_ONE && output.gainR == FIXED_ONE, "gain %u/%u at the start, not full scale", output.gainL,
		  output.gainR);
	set_volume(gain_for_db(-30), gain_for_db(-30));  // a level, adjust 1
	CHECK(output.gainL == FIXED_ONE && output.gainR == FIXED_ONE, "LMS's -30 dB reached the samples (gain %u/%u)",
		  output.gainL, output.gainR);
	set_volume(gain_for_db(-45), gain_for_db(-45));  // a fade's step
	set_volume(0, 0);                                // its end, or a mute
	CHECK(output.gainL == FIXED_ONE && output.gainR == FIXED_ONE, "LMS's silence reached the samples (gain %u/%u)",
		  output.gainL, output.gainR);
	reopen();
	CHECK(output.gainL == FIXED_ONE && output.gainR == FIXED_ONE, "a reopen left gain %u/%u", output.gainL, output.gainR);
	stop();
}

// FIXED SET UP WHILE PAUSED: Fixed set up while LMS was paused found the DragonFly muted at its
// minimum (LMS's pause fade, under -V) and left it there. With -a <f>:<e>:1:<dB> the engine puts the
// held level on, unmuted, at once: with -C the device is not opened until LMS plays.
static void held_level_put_on_at_the_start(void) {
	fdev *d = add_speakers();
	d->db = d->db_min;
	d->mute = 1;
	start(d->uid, "0:1:1:-48.84", 30, false, false);
	CHECK(d->started == 0, "control: opened while off");
	CHECK(fabsf(d->db - -48.84f) < 0.01f && d->mute == 0, "the device is at %.2f dB, mute %u, not -48.84 dB unmuted",
		  d->db, d->mute);
	CHECK(log_count("device volume held at -48.8 dB (was -63.5 dB, muted)") == 1, "no 'held at' line");
	CHECK(log_count("device volume: fixed, holds -48.8 dB") == 1, "the init line does not say it holds");
	stop();
}

// whatever LMS sends, the held level stays, and nothing goes to the agent
static void held_level_is_never_moved_by_lms(void) {
	fdev *d = add_speakers();
	start(d->uid, "0:0:1:-30", 0, false, false);
	set_volume(gain_for_db(-10), gain_for_db(-10));
	set_volume(gain_for_db(-45), gain_for_db(-45));
	set_volume(0, 0);
	CHECK(fabsf(d->db - -30) < 0.01f && d->mute == 0, "LMS moved the held device to %.2f dB, mute %u", d->db, d->mute);
	CHECK(nreports == 0, "%u volume reports", nreports);
	stop();
}

// once per device ID: a level set on the device afterwards stays through a reopen; the same DAC
// plugged in again (a new ID) is held again at its first open
static void held_level_once_per_device(void) {
	fdev *a = add_speakers(), *b;
	start(a->uid, "0:0:1:-30", 0, false, false);
	CHECK(fabsf(a->db - -30) < 0.01f, "control: not held at the start (%.2f dB)", a->db);
	user_set_db(a, -25);
	reopen();
	CHECK(fabsf(a->db - -25) < 0.01f, "a reopen moved the user's -25 dB to %.2f dB", a->db);
	a->present = false;
	b = add_speakers();                               // same UID, new ID, at -20 dB
	default_out = b->id;
	reopen();
	CHECK(fabsf(b->db - -30) < 0.01f, "the device plugged in again is at %.2f dB, not the held -30 dB", b->db);
	stop();
}

// Fixed with no held level (a DAC with no volume control) leaves the device alone
static void fixed_without_a_held_level_leaves_the_device_alone(void) {
	fdev *d = add_speakers();
	d->db = -50;
	d->mute = 1;
	start(d->uid, "0:0:1", 0, false, false);
	set_volume(0, 0);
	CHECK(fabsf(d->db - -50) < 0.01f && d->mute == 1, "the device moved to %.2f dB, mute %u", d->db, d->mute);
	CHECK(log_count("held at") == 0, "a 'held at' line without a held level");
	stop();
}

// controls: a held level needs Fixed, and without Fixed LMS's level scales the samples as before
static void a_held_level_needs_fixed(void) {
	fdev *d = add_speakers();
	start(d->uid, "0:0:0:-30", 0, false, false);
	CHECK(fabsf(d->db - -20) < 0.01f, "a held level without Fixed moved the device to %.2f dB", d->db);
	set_volume(gain_for_db(-30), gain_for_db(-30));
	CHECK(output.gainL == gain_for_db(-30), "without Fixed, LMS's -30 dB is not in the samples (gain %u)", output.gainL);
	stop();
}

// -V with Fixed: Fixed wins, so LMS never sets the device and nothing watches it
static void fixed_ignores_device_volume(void) {
	fdev *d = add_speakers();
	start(d->uid, "0:0:1", 0, true, false);
	set_volume(gain_for_db(-30), gain_for_db(-30));
	CHECK(fabsf(d->db - -20) < 0.01f, "-V with Fixed moved the device to %.2f dB", d->db);
	CHECK(output.gainL == FIXED_ONE, "LMS's -30 dB reached the samples (gain %u)", output.gainL);
	CHECK(log_count("fixed volume: -V ignored") == 1, "no '-V ignored' line");
	user_set_db(d, -35);
	CHECK(nreports == 0, "%u volume reports: the device is watched", nreports);
	stop();
}

// pins READ-BACK IS NOT THE LEVEL SET: a device that lands 1 dB off the level set is not mistaken
// for the user
static void own_change_with_a_coarse_read_back_is_not_reported(void) {
	fdev *d = add_speakers();
	d->step = 2.0f;
	start(d->uid, "0:0", 0, true, false);
	set_volume(gain_for_db(-24.5f), gain_for_db(-24.5f));
	CHECK(fabsf(d->db - -24.5f) > 0.6f, "control: the read-back should miss the level set (%.2f)", d->db);
	advance_ms(600);
	notify(d->id, kAudioDevicePropertyVolumeScalar); // a late duplicate notification
	CHECK(nreports == 0, "%u report(s) of the engine's own change", nreports);
	stop();
}

// pins VOLUME BOTH WAYS: a user change is reported once; a jitter within 0.6 dB is not; a mute is
static void user_change_reported_once_and_mute_reported(void) {
	fdev *d = add_speakers();
	start(d->uid, "0:0", 0, true, false);
	user_set_db(d, -30);
	notify(d->id, kAudioDevicePropertyVolumeScalar); // the same change, announced twice
	user_set_db(d, -30.4f);
	CHECK(nreports == 1, "%u reports, not 1", nreports);
	user_set_mute(d, 1);
	int muted = -1;
	CHECK(nreports == 2 && sscanf(reports[1], "lyrionplay:volume %*f %d", &muted) == 1 && muted == 1, "mute: '%s'",
		  nreports == 2 ? reports[1] : "(none)");
	CHECK_FLUSHED();                          // notify waits for the listener, so its flush is done
	stop();
}

// The Melomania P100 as measured 2026-10-14 (A DB PROPERTY CAN BE STUCK): Bluetooth, volume on
// channels 1 and 2 only, -40..0 dB, a dB property that reads 0.00 at every level, writes that land
// where DecibelsToScalar says; at scalar 0.478 (-20.88 dB), where Simon left it
static fdev *add_melomania(void) {
	fdev *d = add_dev("00-1F-F0-24-34-DF:output", "Melomania P100");
	d->volume = d->chan_volume = d->stuck_db = true;
	d->db_min = -40;
	d->db_max = 0;
	d->db = -20.88f;
	d->mute_ctl = true;
	if (!default_out) default_out = d->id;
	return d;
}

// pins A DB PROPERTY CAN BE STUCK: on a device whose dB property reads the top of its range at every
// level, the level is its scalar through the HAL's conversion, so the macOS slider reaches LMS at
// its real level (it reached it not at all: Simon, 2026-10-14), and LMS's own level, written through
// the dB property, is recorded as the engine's and not reported back
static void a_stuck_db_reading_is_read_through_the_scalar(void) {
	fdev *d = add_melomania();
	start(d->uid, "0:0", 0, true, false);
	user_set_db(d, -30);                      // the macOS slider: the scalar moves, the dB property stays 0.00
	CHECK(nreports == 1 && !strcmp(reports[0], "lyrionplay:volume -30.00 0 -1 1"), "the slider: %u report(s), '%s'",
		  nreports, last_report());
	set_volume(gain_for_db(-25), gain_for_db(-25));   // LMS's level
	CHECK(fabsf(d->db - -25) < 0.01f, "control: LMS's level landed at %.2f dB, not -25", d->db);
	advance_ms(600);                          // past the settle window
	notify(d->id, kAudioDevicePropertyVolumeScalar);  // a late notification of LMS's own change
	CHECK(nreports == 1, "LMS's own level reported back as the user's: '%s'", last_report());
	user_set_db(d, -35);
	CHECK(nreports == 2 && !strcmp(reports[1], "lyrionplay:volume -35.00 0 1 1"), "the slider again: '%s'", last_report());
	user_set_db(d, 0);                        // full: the dB property's 0.00 is right there
	CHECK(nreports == 3 && !strcmp(reports[2], "lyrionplay:volume 0.00 0 1 1"), "full: '%s'", last_report());
	CHECK_FLUSHED();
	stop();
}

// pins SCALAR TO DB IS NOT THE DB PROPERTY: a working dB property stays the level, whatever the HAL's
// conversion says (on the speakers it says -39.03 dB where the property reads -24.08), so the stuck
// rule changes nothing on the speakers or the DragonFly
static void a_working_db_reading_stays_the_level(void) {
	fdev *d = add_speakers();
	d->curved_conversion = true;              // scalar 0.528 (-30 dB) converts to -45.8 dB
	start(d->uid, "0:0", 0, true, false);
	user_set_db(d, -30);
	CHECK(nreports == 1 && !strcmp(reports[0], "lyrionplay:volume -30.00 0 -1 1"), "mid-range: '%s'", last_report());
	user_set_db(d, 0);
	CHECK(nreports == 2 && !strcmp(reports[1], "lyrionplay:volume 0.00 0 -1 1"), "full: '%s'", last_report());
	stop();
}

// pins: a DAC with no volume control (the FiiO) is never watched, read or reported, and LMS's level
// is software gain, whatever -V asks; the stuck rule has no control there to look at (Simon,
// 2026-10-14: "couldnt this get confused with a DAC that has no volume control")
static void a_dac_with_no_volume_control_is_never_read_or_reported(void) {
	fdev *d = add_dac();
	int watched = 0;
	start(d->uid, "0:1", 0, true, false);
	CHECK(!ca.dev_has_volume, "control: the DAC reads as having a volume control");
	pthread_mutex_lock(&hal);
	for (int i = 0; i < 32; i++) {
		watched += listeners[i].used && listeners[i].obj == d->id && listeners[i].sel == kAudioDevicePropertyVolumeScalar;
	}
	pthread_mutex_unlock(&hal);
	CHECK(!watched, "%d volume listener(s) on a DAC with no volume control", watched);
	set_volume(gain_for_db(-20), gain_for_db(-20));
	CHECK(output.gainL == gain_for_db(-20) && output.gainR == gain_for_db(-20),
		  "LMS's level is not software gain: %u/%u", output.gainL, output.gainR);
	notify(d->id, kAudioDevicePropertyVolumeScalar);
	CHECK(nreports == 0, "%u report(s) from a DAC with no volume control", nreports);
	stop();
}

// LMS's answers, as the rig sent them (LMS 9.1.2, 2026-10-14, a silent stand-in player): the gain
// of each whole volume, written here as measured, not computed, so the engine's arithmetic is checked
// against LMS and not against itself. The agent asks for 40 at -29.60 and -29.40 dB, 41 at -29.11,
// 42 at -28.61, 33 at -33.05 (LMSVolume.volume(forDB:), pinned in both suites).
#define LMS_VOL33 1458u
#define LMS_VOL40 2048u                  // -30.10 dB as LMS puts it on
#define LMS_VOL41 2304u                  // 41 and 42 share it: LMS's own 8-bit rounding
#define LMS_VOL42 2304u
static void lms_sends(unsigned gain) { set_volume(gain, gain); }

// pins: the whole volume the engine expects the agent to ask for, and LMS's gain for it. The dB ->
// volume rows are the same as PlayerCoreTests `theAgentsWholeVolumeIsTheEnginesToo`: change both or
// neither, or the engine no longer knows LMS's answers and puts them on again
static void the_engine_knows_lms_answer_to_each_report(void) {
	static const struct { float dB; int volume; } rows[] = {
		{ -74.00f, 1 }, { -100.00f, 1 }, { -63.50f, 7 }, { -50.00f, 16 }, { -37.00f, 25 }, { -36.75f, 26 },
		{ -33.05f, 33 }, { -30.00f, 39 }, { -29.60f, 40 }, { -29.40f, 40 }, { -29.35f, 41 }, { -29.11f, 41 },
		{ -28.61f, 42 }, { -20.00f, 59 }, { -0.20f, 100 }, { 0.00f, 100 }, { 5.00f, 100 },
		{ -29.3549f, 41 },             // printed -29.35, which the agent reads: 41; the level itself is nearer 40
	};
	for (unsigned i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
		int v = agent_volume(rows[i].dB);
		CHECK(v == rows[i].volume, "%.2f dB: volume %d, the agent asks for %d", rows[i].dB, v, rows[i].volume);
	}
	CHECK(lms_gain(33) == LMS_VOL33 && lms_gain(40) == LMS_VOL40 && lms_gain(41) == LMS_VOL41 && lms_gain(42) == LMS_VOL42,
		  "LMS's gains: 33 %u, 40 %u, 41 %u, 42 %u, not as the rig sent them", lms_gain(33), lms_gain(40), lms_gain(41),
		  lms_gain(42));
	CHECK(lms_gain(0) == 0, "volume 0 is silence, not %u", lms_gain(0));
}

// pins MAC SLIDER LAG AND THE BLUETOOTH HEADSET (the lag, measured 2026-10-14 on the Melomania): LMS's
// answer to a reported level (two audgs) is not put on, so a drag is not pulled back to an older level
// and no settle window swallows the moves after it; during a drag the answer to an older report comes
// after a newer report
static void lms_answer_to_a_reported_level_is_not_put_on(void) {
	fdev *d = add_speakers();
	start(d->uid, "0:0", 0, true, false);
	user_set_db(d, -29.40f);                  // the macOS slider, between LMS's 40 and 41: reported
	unsigned writes = d->vol_writes;
	lms_sends(LMS_VOL40);
	lms_sends(LMS_VOL40);                     // and its second audg
	CHECK(fabsf(d->db - -29.40f) < 0.01f, "LMS's answer moved the device to %.2f dB", d->db);
	CHECK(d->vol_writes == writes, "%u write(s) for LMS's answer", d->vol_writes - writes);
	user_set_db(d, -33.05f);                  // a drag: two reports
	user_set_db(d, -28.61f);
	lms_sends(LMS_VOL33);
	lms_sends(LMS_VOL33);                     // the answer to the older one, after the newer report
	CHECK(fabsf(d->db - -28.61f) < 0.01f, "the drag was pulled back to %.2f dB", d->db);
	lms_sends(LMS_VOL42);
	lms_sends(LMS_VOL42);
	CHECK(fabsf(d->db - -28.61f) < 0.01f && d->vol_writes == writes, "the drag ended at %.2f dB, %u write(s)",
		  d->db, d->vol_writes - writes);
	user_set_db(d, -20);                      // straight after: reported, not swallowed
	CHECK(nreports == 4 && !strcmp(reports[3], "lyrionplay:volume -20.00 0 1 1"), "the move after the answers: %u report(s), '%s'",
		  nreports, last_report());
	stop();
}

// pins /code-review 2026-10-15 (6) finding 5: during a drag, the Mac's next move reported while LMS's
// answer to the one before waits for the reports. The listener stamps a report under lv.lock, so the
// move lands in the gap between put_lms_level reading the time and taking the lock only while the time
// is read before it; then the move's report was newer than that time, now - at wrapped, every report
// read as expired, and the answer was put on, pulling the drag back. Read under the lock, the move
// waits for it (here: is made once the answer is done), the one order left.
static fdev *race_dev;
static bool race_waited;
static void the_mac_moves_while_the_answer_waits(void) {
	if (pthread_mutex_trylock(&lv.lock) != 0) {   // held: the time was read under it
		race_waited = true;
		return;
	}
	pthread_mutex_unlock(&lv.lock);
	advance_ms(1);                                 // stamped after the time the answer read
	user_set_db(race_dev, -28.61f);
}

static void lms_answer_during_a_drag_is_not_put_on(void) {
	fdev *d = race_dev = add_speakers();
	start(d->uid, "0:0", 0, true, false);
	user_set_db(d, -29.40f);                  // a drag's first move: reported, LMS answers 40
	unsigned writes = d->vol_writes;
	clock_hook_thread = pthread_self();
	atomic_store(&during_next_clock_read, the_mac_moves_while_the_answer_waits);
	lms_sends(LMS_VOL40);                     // the answer, the next move landing as it reads the time
	if (race_waited) user_set_db(d, -28.61f); // the move, once the lock is let go
	CHECK(!atomic_load(&during_next_clock_read), "control: the answer read no time");
	CHECK(nreports == 2, "%u report(s), not the drag's two", nreports);
	CHECK(fabsf(d->db - -28.61f) < 0.01f, "LMS's answer pulled the drag back to %.2f dB", d->db);
	CHECK(d->vol_writes == writes, "%u write(s) for LMS's answer", d->vol_writes - writes);
	lms_sends(LMS_VOL40);                     // its second audg
	lms_sends(LMS_VOL42);                     // then the answer to the move
	lms_sends(LMS_VOL42);
	CHECK(fabsf(d->db - -28.61f) < 0.01f && d->vol_writes == writes, "the drag ended at %.2f dB, %u write(s)",
		  d->db, d->vol_writes - writes);
	stop();
}

// pins Simon's rule (2026-10-14: "What I dont want is to change again after a track change"): LMS
// sends its saved level at every connect and stream start (LMS SENDS VOLUME ON CONNECT), and the
// device does not move for it: not after a Mac move, not long after, not after Material's level
static void a_track_or_album_change_puts_nothing_on(void) {
	fdev *d = add_speakers();
	start(d->uid, "0:0", 0, true, false);
	user_set_db(d, -29.40f);
	lms_sends(LMS_VOL40);
	lms_sends(LMS_VOL40);
	unsigned writes = d->vol_writes;
	lms_sends(LMS_VOL40);                     // the next track's stream
	advance_ms(6000);                         // past the time an answer is looked for
	lms_sends(LMS_VOL40);                     // an album from stopped: _Stream, then play
	lms_sends(LMS_VOL40);
	CHECK(fabsf(d->db - -29.40f) < 0.01f, "a track change moved the device to %.2f dB (LMS's 40 is -30.10)", d->db);
	CHECK(d->vol_writes == writes, "%u write(s) at the track changes", d->vol_writes - writes);
	lms_sends(LMS_VOL33);                     // Material's slider
	CHECK(fabsf(d->db - -33.06f) < 0.02f, "control: Material's level was not put on (%.2f dB)", d->db);
	writes = d->vol_writes;
	lms_sends(LMS_VOL33);                     // its second audg, then a track change
	lms_sends(LMS_VOL33);
	CHECK(d->vol_writes == writes, "%u write(s) for Material's level sent again", d->vol_writes - writes);
	stop();
}

// pins: when the Mac's move did not reach LMS (the send failed), a track change still leaves the
// device where the user put it; also when only an earlier report of a drag was answered
static void a_track_change_leaves_a_move_lms_never_got(void) {
	fdev *d = add_speakers();
	start(d->uid, "0:0", 0, true, false);
	user_set_db(d, -29.40f);
	lms_sends(LMS_VOL40);
	user_set_db(d, -25);                      // reported, never answered
	advance_ms(6000);
	lms_sends(LMS_VOL40);                     // the next track
	CHECK(fabsf(d->db - -25) < 0.01f, "a track change moved the device to %.2f dB", d->db);
	user_set_db(d, -33.05f);                  // a drag: two reports,
	user_set_db(d, -28.61f);
	lms_sends(LMS_VOL33);                     // only the first answered
	lms_sends(LMS_VOL33);
	advance_ms(6000);
	lms_sends(LMS_VOL33);                     // the next track
	CHECK(fabsf(d->db - -28.61f) < 0.01f, "a track change after a drag moved the device to %.2f dB", d->db);
	stop();
}

// pins: after a pause and a resume (LMS fades to 0, then up to its saved level), the device ends
// exactly where the Mac left it, not at LMS's rounded level
static void a_resume_ends_where_the_mac_left_the_device(void) {
	fdev *d = add_speakers();
	start(d->uid, "0:0", 0, true, false);
	user_set_db(d, -29.40f);
	lms_sends(LMS_VOL40);
	lms_sends(LMS_VOL40);
	lms_sends(gain_for_db(-36));              // the pause fade
	lms_sends(gain_for_db(-50));
	lms_sends(0);
	CHECK(d->mute == 1, "control: the pause fade did not mute");
	lms_sends(0);                             // the resume: 0, then the fade up
	lms_sends(gain_for_db(-50));
	lms_sends(gain_for_db(-36));
	lms_sends(LMS_VOL40);                     // its last step, the saved level
	CHECK(fabsf(d->db - -29.40f) < 0.01f && d->mute == 0, "the resume ended at %.2f dB (mute %u), not the Mac's -29.40",
		  d->db, d->mute);
	stop();
}

// pins: every LMS level that is not an answer to a report is put on: Material's slider one LMS step
// away (one 8-bit gain step: a level tolerance would have taken it for an answer), another level, a
// mute; and back at the level the Mac set, the Mac's exact level
static void every_other_lms_level_is_put_on(void) {
	fdev *d = add_speakers();
	start(d->uid, "0:0", 0, true, false);
	user_set_db(d, -29.60f);
	lms_sends(LMS_VOL40);
	lms_sends(LMS_VOL41);                     // Material, one step up
	CHECK(fabsf(d->db - -29.08f) < 0.02f, "Material's 41 was not put on: %.2f dB", d->db);
	lms_sends(LMS_VOL33);
	CHECK(fabsf(d->db - -33.06f) < 0.02f, "Material's 33 was not put on: %.2f dB", d->db);
	lms_sends(0);
	CHECK(d->mute == 1, "LMS's mute was not put on");
	lms_sends(LMS_VOL40);                     // Material back to 40
	CHECK(fabsf(d->db - -29.60f) < 0.01f && d->mute == 0, "back at 40: %.2f dB, mute %u", d->db, d->mute);
	stop();
}

// pins: a level LMS put on between a report and its answer clears the reports, so the late answer is
// put on: device and LMS end at the same level
static void a_level_put_on_clears_the_reports(void) {
	fdev *d = add_speakers();
	start(d->uid, "0:0", 0, true, false);
	user_set_db(d, -33.05f);                  // reported: LMS will answer 33
	lms_sends(LMS_VOL41);                     // Material's level lands first
	lms_sends(LMS_VOL33);                     // then the answer: LMS is at 33 now
	CHECK(fabsf(d->db - -33.06f) < 0.02f, "the device stayed at %.2f dB while LMS is at 33", d->db);
	stop();
}

// pins: a report LMS never answered is forgotten after ECHO_NS, so Material's slider set later to
// that level is put on (taken for its answer, it was not heard: the device stayed at -20)
static void a_report_never_answered_is_forgotten(void) {
	fdev *d = add_speakers();
	start(d->uid, "0:0", 0, true, false);
	user_set_db(d, -33.05f);                  // reported: LMS would answer 33; the send failed
	user_set_db(d, -20);                      // and this one too
	advance_ms(6000);
	lms_sends(LMS_VOL33);                     // Material's slider, to 33
	CHECK(fabsf(d->db - -33.06f) < 0.02f, "Material's 33 was not put on: %.2f dB", d->db);
	stop();
}

// pins: a level put on when the device opens (_ca_open's pending level) goes through the same rules
static void a_pending_level_goes_through_the_same_rules(void) {
	fdev *d = add_speakers();
	sleep_us_per_s = 1000000;                 // the engine's own monitor stays out of the way
	start(d->uid, "0:0", 0, true, false);
	user_set_db(d, -29.40f);
	lms_sends(LMS_VOL40);
	output.state = OUTPUT_OFF;
	reopen();                                 // the idle release
	d->present = false;
	lms_sends(LMS_VOL40);                     // a stream start while it is away: pending
	d->present = true;
	output.state = OUTPUT_STOPPED;
	unsigned writes = d->vol_writes;
	reopen();                                 // as the monitor: the pending level
	CHECK(fabsf(d->db - -29.40f) < 0.01f && d->vol_writes == writes, "the open moved the device to %.2f dB (%u write(s))",
		  d->db, d->vol_writes - writes);
	stop();
}

// pins: at an engine start, LMS's first level (sent at the connect) is not put on when it is the one
// the device's own level gives: the device stays where the Mac left it
static void an_engine_start_keeps_the_device_where_it_is(void) {
	fdev *d = add_speakers();
	d->db = -29.40f;
	start(d->uid, "0:0", 0, true, false);
	unsigned writes = d->vol_writes;
	lms_sends(LMS_VOL40);                     // the connect
	lms_sends(LMS_VOL40);                     // the first stream
	CHECK(fabsf(d->db - -29.40f) < 0.01f && d->vol_writes == writes, "the start moved the device to %.2f dB (%u write(s))",
		  d->db, d->vol_writes - writes);
	stop();
}

// control: a level LMS changed while the engine was down is put on at the start, as before
static void an_engine_start_puts_on_a_level_lms_changed(void) {
	fdev *d = add_speakers();
	d->db = -29.40f;
	start(d->uid, "0:0", 0, true, false);
	lms_sends(LMS_VOL33);
	CHECK(fabsf(d->db - -33.06f) < 0.02f, "LMS's 33 was not put on at the start: %.2f dB", d->db);
	stop();
}

// pins: a muted device at the start is not taken as LMS's level: LMS's level unmutes it
static void an_engine_start_unmutes_a_muted_device(void) {
	fdev *d = add_speakers();
	d->db = -29.40f;
	d->mute = 1;
	start(d->uid, "0:0", 0, true, false);
	lms_sends(LMS_VOL40);
	CHECK(d->mute == 0, "LMS's level left the device muted");
	stop();
}

// pins: a device back with a new ID starts afresh: what was known of the old ID is not used
static void a_device_back_with_a_new_id_starts_afresh(void) {
	fdev *a = add_speakers(), *b;
	start(a->uid, "0:0", 0, true, false);
	user_set_db(a, -29.40f);
	lms_sends(LMS_VOL40);
	a->present = false;
	b = add_speakers();                       // same UID, new ID, at -20 dB as macOS left it
	default_out = b->id;
	reopen();
	lms_sends(LMS_VOL40);                     // the next stream
	CHECK(fabsf(b->db - -30.10f) < 0.02f, "the new ID is at %.2f dB, not LMS's 40 (-30.10)", b->db);
	stop();
}

// pins Simon's fix (2026-10-14: a Mac move while LMS is muted "should unmute LMS and move it the
// correct position"): with LMS muted the device sits at its minimum, muted; the Mac's unmute key
// alone is reported as not moved (the agent asks LMS to unmute to its kept volume), a level the user
// moves as moved (the agent sets LMS to it, which unmutes LMS); a slider that unmutes and moves at
// once is one report, moved
static void an_unmute_alone_is_not_a_moved_level(void) {
	fdev *d = add_speakers();
	start(d->uid, "0:0", 0, true, false);
	lms_sends(LMS_VOL40);
	lms_sends(0);                             // LMS mutes: the device at its minimum, muted
	CHECK(d->mute == 1, "control: LMS's mute was not put on");
	advance_ms(600);
	user_set_mute(d, 0);                      // the Mac's unmute key
	CHECK(nreports == 1 && !strcmp(reports[0], "lyrionplay:volume -63.50 0 0 0"), "the unmute: %u report(s), '%s'",
		  nreports, last_report());
	user_set_db(d, -30);                      // the Mac's slider
	CHECK(nreports == 2 && !strcmp(reports[1], "lyrionplay:volume -30.00 0 0 1"), "the move: '%s'", last_report());
	user_set_mute(d, 1);
	pthread_mutex_lock(&hal);
	d->mute = 0;                              // the slider moved on a muted device: unmuted and moved
	d->db = -25;
	pthread_mutex_unlock(&hal);
	notify(d->id, kAudioDevicePropertyMute);
	notify(d->id, kAudioDevicePropertyVolumeScalar);
	CHECK(nreports == 4 && !strcmp(reports[3], "lyrionplay:volume -25.00 0 0 1"), "unmuted and moved: %u report(s), '%s'",
		  nreports, last_report());
	stop();
}

// pins: -X (linear) reports nothing
static void linear_mode_reports_nothing(void) {
	fdev *d = add_speakers();
	start(d->uid, "0:0", 0, true, true);
	user_set_db(d, -30);
	CHECK(nreports == 0, "%u reports in linear mode", nreports);
	stop();
}

// pins the idle release: exclusive access only while the output is on
static void exclusive_released_when_the_output_goes_off(void) {
	fdev *d = add_dac();
	start(d->uid, "0:1", 0, false, false);
	CHECK(d->hog == getpid() && d->started == 1, "control: not opened exclusively (owner %d)", d->hog);
	output.state = OUTPUT_OFF;
	reopen();
	CHECK(d->hog == -1, "still exclusive with the output off (owner %d)", d->hog);
	stop();
}

// pins bit-perfect rate switching: the device takes the track's rate, in 32-bit integer
static void device_follows_the_track_rate(void) {
	fdev *d = add_dac();
	start(d->uid, "0:1", 0, false, false);
	output.current_sample_rate = 96000;
	reopen();
	CHECK(d->rate == 96000, "device at %.0f Hz, not 96000", d->rate);
	CHECK(d->phys.mBitsPerChannel == 32 && !(d->phys.mFormatFlags & kAudioFormatFlagIsFloat), "physical format %u-bit%s",
		  (unsigned)d->phys.mBitsPerChannel, (d->phys.mFormatFlags & kAudioFormatFlagIsFloat) ? " float" : "");
	CHECK(log_count("opened Test DAC at 96000 Hz, exclusive") == 1, "no 'opened ... exclusive' line");
	stop();
}

// review after 0.2.2, finding 4: the agent stops the engine (a settings change, Off) while the
// monitor is opening the device, unlocked, for up to 3 s of relock. Close found nothing open and
// returned, and the engine then freed the output buffer while the monitor went on to take
// exclusive access and start an IOProc on it.
static _Atomic bool opening;
static void relock_takes_a_while(void) {
	atomic_store(&opening, true);
	usleep(300000);
}
static void close_while_the_monitor_opens_leaves_nothing_running(void) {
	fdev *d = add_dac();
	d->rate = 48000;                          // so the open changes the rate
	start(d->uid, "0:1", 30, false, false);   // -C 30: off, the monitor waits for output on
	CHECK(d->started == 0 && d->hog == -1, "control: opened while off");
	during_next_rate_change = relock_takes_a_while;
	output.state = OUTPUT_STOPPED;            // a play from idle: the monitor opens
	WAIT_FOR(atomic_load(&opening));
	CHECK(atomic_load(&opening), "control: the monitor never started opening");
	output_close_coreaudio();
	unsigned started = d->started, procs = d->procs;
	pid_t hog = d->hog;
	WAIT_FOR(atomic_load(&live_threads) == 0); // the old code's monitor carries on meanwhile
	CHECK(started == 0 && d->started == 0, "an IOProc is running after close (%u at return, %u after)", started, d->started);
	CHECK(procs == 0 && d->procs == 0, "an IOProc exists after close (%u at return, %u after)", procs, d->procs);
	CHECK(hog == -1 && d->hog == -1, "exclusive after close (owner %d at return, %d after)", hog, d->hog);
}

// the same, a moment later, as it happened live (2026-10-11 10:06:41, FiiO): the monitor has passed
// its last look at `running` and is starting the device when close comes. Close must wait for the
// start, then stop the device and give it back, before the engine frees the output buffer.
static void close_while_the_monitor_starts_the_device_stops_it(void) {
	fdev *d = add_dac();
	d->rate = 48000;
	start(d->uid, "0:1", 30, false, false);
	during_next_start = relock_takes_a_while;
	output.state = OUTPUT_STOPPED;
	WAIT_FOR(atomic_load(&opening));
	CHECK(atomic_load(&opening), "control: the monitor never started the device");
	output_close_coreaudio();
	unsigned started = d->started, procs = d->procs;
	pid_t hog = d->hog;
	WAIT_FOR(atomic_load(&live_threads) == 0);
	CHECK(started == 0 && d->started == 0, "the device runs after close (%u at return, %u after)", started, d->started);
	CHECK(procs == 0 && d->procs == 0, "an IOProc exists after close (%u at return, %u after)", procs, d->procs);
	CHECK(hog == -1 && d->hog == -1, "exclusive after close (owner %d at return, %d after)", hog, d->hog);
	CHECK(log_count("opened Test DAC") == 1, "control: the open did not finish (%u)", log_count("opened Test DAC"));
}

// the fix above must not make close wait out a monitor that is only waiting to retry (up to 5 s):
// the agent kills an engine that has not stopped within 3 s
static void close_does_not_wait_for_a_monitor_between_retries(void) {
	fdev *d = add_dac();
	struct timespec t0, t1;
	d->hog = 4242;                            // another app holds it: the monitor waits 2 s, 4 s, ...
	sleep_us_per_s = 1000000;                 // real seconds
	start(d->uid, "0:1", 0, false, false);
	WAIT_FOR(nsleeps >= 1);
	CHECK(nsleeps >= 1, "control: the monitor is not waiting to retry");
	clock_gettime(CLOCK_MONOTONIC, &t0);
	output_close_coreaudio();
	clock_gettime(CLOCK_MONOTONIC, &t1);
	long ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
	CHECK(ms < 500, "close took %ld ms with the monitor between retries", ms);
}

// review after 0.2.2, finding 3 (TWO RATE SWITCHES AT PLAY): a play from idle opened the DAC at
// the last track's rate (44.1 kHz), then the track start reopened it at the track's own: two
// switches, ~0.7 s later than one (engine.log 2026-10-10, FiiO and DragonFly, 48 kHz tracks)
static void a_play_from_idle_switches_the_rate_once(void) {
	fdev *d = add_dac();
	d->rate = 96000;                          // where another app left it
	start(d->uid, "0:1", 30, false, false);   // -C 30: off; the last track was 44.1 kHz
	play_from_idle(48000, true);
	WAIT_FOR(d->started == 1);
	CHECK(d->started == 1, "control: never opened");
	CHECK(d->rate == 48000, "opened at %.0f Hz, not the track's 48000", d->rate);
	CHECK(d->rate_changes == 1, "%u rate changes, not 1", d->rate_changes);
	// the IOProc plays it at that rate: through the buffering and the track start, no reopen
	run_ioproc();
	CHECK(write_calls > 0, "the IOProc took nothing while the track buffered");
	CHECK(!output.ca_reopen, "reopen asked while the track buffered");
	output.state = OUTPUT_RUNNING;
	run_ioproc();
	CHECK(output.current_sample_rate == 48000 && !output.track_start, "control: the track start was not reached");
	CHECK(!output.ca_reopen, "reopen asked at the track start");
	CHECK(d->rate_changes == 1 && log_count("opened Test DAC") == 1, "%u rate changes, %u opens", d->rate_changes,
		  log_count("opened Test DAC"));
	stop();
}

// the monitor sees the play before the decoder has found the track's rate (half the plays on the
// DragonFly, 2026-10-10): it waits for it, then opens once at that rate
static void a_play_waits_for_the_decoder_and_switches_the_rate_once(void) {
	fdev *d = add_dac();
	d->rate = 96000;
	usleep_div = 1;                           // real 10 ms looks, so the decoder lands among them
	start(d->uid, "0:1", 30, false, false);
	play_from_idle(48000, false);             // the output is on; the rate is not known yet
	WAIT_FOR(atomic_load(&track_waits) >= 2);
	CHECK(atomic_load(&track_waits) >= 2 && d->started == 0, "control: the monitor did not wait (%u looks, started %d)",
		  atomic_load(&track_waits), d->started);
	LOCK;
	_decoder_finds(48000);                    // the decoder finds the first track
	UNLOCK;
	WAIT_FOR(d->started == 1);
	CHECK(d->rate == 48000 && d->rate_changes == 1, "at %.0f Hz after %u changes, not 48000 after 1", d->rate,
		  d->rate_changes);
	CHECK(log_count("track rate found after") == 1, "no 'track rate found' line");
	stop();
}

// the wait is capped: a decoder that has found nothing after 150 ms (a slow stream) is not waited
// for any longer; the monitor opens at the last track's rate, and the track start reopens, as
// before the fix
static void a_play_the_decoder_is_slow_for_opens_after_150_ms_as_before(void) {
	fdev *d = add_dac();
	struct timespec t0, t1;
	d->rate = 96000;
	usleep_div = 1;
	start(d->uid, "0:1", 30, false, false);
	clock_gettime(CLOCK_MONOTONIC, &t0);
	play_from_idle(48000, false);
	WAIT_FOR(d->started == 1);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	long ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
	CHECK(d->started == 1 && d->rate == 44100, "opened at %.0f Hz (started %d), not at the last rate 44100", d->rate, d->started);
	CHECK(atomic_load(&track_waits) == TRACK_WAIT_POLLS, "%u looks, not %u", atomic_load(&track_waits), TRACK_WAIT_POLLS);
	CHECK(log_count("track rate not found after 150 ms") == 1, "no 'not found after 150 ms' line");
	CHECK(ms < 600, "opened %ld ms after the play: up to 100 ms to notice it, 150 ms of waiting, then the open", ms);
	LOCK;
	_decoder_finds(48000);                    // the decoder, after the open
	output.state = OUTPUT_RUNNING;
	UNLOCK;
	run_ioproc();
	CHECK(output.ca_reopen, "no reopen for the track's 48 kHz");
	output.ca_reopen = false;
	reopen();                                 // as slimproto
	CHECK(d->rate == 48000, "reopened at %.0f Hz", d->rate);
	stop();
}

// the wait is only for a play: a resume after the idle release (LMS sends 'u', so the output goes
// straight to running) opens at once at the paused track's rate
static void a_resume_does_not_wait(void) {
	fdev *d = add_dac();
	usleep_div = 1;
	start(d->uid, "0:1", 30, false, false);
	LOCK;
	output.state = OUTPUT_RUNNING;
	UNLOCK;
	WAIT_FOR(d->started == 1);
	CHECK(d->started == 1 && d->rate == 44100, "not opened at the paused track's rate (%.0f Hz)", d->rate);
	CHECK(atomic_load(&track_waits) == 0, "a resume waited %u looks for a track rate", atomic_load(&track_waits));
	stop();
}

// pins the gapless boundary: a track at another rate starting while the device plays still stops
// the IOProc and reopens at the new rate (the opening-rate rule must not cover a running device)
static void a_gapless_track_at_another_rate_reopens(void) {
	fdev *d = add_dac();
	start(d->uid, "0:1", 0, false, false);   // playing at 44.1 kHz
	CHECK(d->started == 1 && d->rate == 44100, "control: not playing at 44100");
	LOCK;
	outputbuf->readp = outputbuf->writep = outputbuf->buf;
	output.state = OUTPUT_RUNNING;
	_decoder_finds(96000);                    // the next track's start is the next frame
	UNLOCK;
	run_ioproc();
	CHECK(output.current_sample_rate == 96000, "control: the track start was not reached");
	CHECK(output.ca_reopen, "no reopen at a 44.1 -> 96 kHz boundary");
	output.ca_reopen = false;
	reopen();
	CHECK(d->rate == 96000 && d->rate_changes == 1, "at %.0f Hz after %u changes", d->rate, d->rate_changes);
	stop();
}

// plays IOProc calls until the pending track has started and its silence is over (or a reopen is
// asked); false if that took too many calls
static bool play_through_the_track_start(void) {
	for (int i = 0; i < 100000; i++) {
		run_ioproc();
		if (output.ca_reopen) return true;
		if (!output.track_start && output.state == OUTPUT_RUNNING) return true;
	}
	return false;
}

// RATE DELAY STRETCHED AT PLAY (found 2026-10-11 in the TWO RATE SWITCHES fix): with "Silence on a
// rate change" set, a play from idle after a higher-rate track opened the device at the new rate,
// and output.c's first half of the silence, counted at the old rate, then lasted old/new times as
// long: here 96k -> 44.1k with 2000 ms, 2.18 s + 1 s, where the old code left 1 s after the switch
static void the_rate_delay_is_not_stretched_on_a_play_from_idle(void) {
	fdev *d = add_dac();
	d->rate = 96000;
	start_rate_delay = 2000;
	start(d->uid, "0:1", 30, false, false);
	LOCK;
	output.current_sample_rate = 96000;       // the last track was 96 kHz
	UNLOCK;
	play_from_idle(44100, true);
	WAIT_FOR(d->started == 1);
	CHECK(d->started == 1 && d->rate == 44100, "control: not opened at the track's 44100 (%.0f Hz)", d->rate);
	output.state = OUTPUT_RUNNING;
	CHECK(play_through_the_track_start(), "the track start was never reached");
	CHECK(!output.ca_reopen, "a reopen was asked");
	CHECK(fabs(silence_s - 1.0) < 0.01, "%.2f s of silence before the music, not the 1.00 s after the switch", silence_s);
	CHECK(output.current_sample_rate == 44100 && !output.delay_active, "control: the start was not taken cleanly");
	stop();
}

// pins the rate delay at a gapless boundary, where the device plays the old rate: half before the
// switch at the old rate, half after it at the new one
static void the_rate_delay_at_a_gapless_boundary_is_both_halves(void) {
	fdev *d = add_dac();
	start_rate_delay = 2000;
	start(d->uid, "0:1", 0, false, false);   // playing at 44.1 kHz
	LOCK;
	outputbuf->readp = outputbuf->writep = outputbuf->buf;
	output.state = OUTPUT_RUNNING;
	_decoder_finds(96000);
	UNLOCK;
	CHECK(play_through_the_track_start() && output.ca_reopen, "no reopen at the 44.1 -> 96 kHz boundary");
	CHECK(fabs(silence_s - 1.0) < 0.01, "%.2f s of silence before the switch, not 1.00", silence_s);
	output.ca_reopen = false;
	reopen();
	CHECK(d->rate == 96000, "control: reopened at %.0f Hz", d->rate);
	for (int i = 0; i < 100000 && output.state == OUTPUT_PAUSE_FRAMES; i++) run_ioproc();
	CHECK(fabs(silence_s - 2.0) < 0.01, "%.2f s of silence in all, not 2.00 (1 before, 1 after)", silence_s);
	stop();
}

// frames of the last IOProc call of one kind
static unsigned frames_of(enum kind k) {
	unsigned n = 0, t, pos;
	for (unsigned i = 0; i < io_frames; i++) n += classify(io_samples[2 * i], io_samples[2 * i + 1], &t, &pos) == k;
	return n;
}

// /code-review 2026-10-11, finding 1: a play from idle after a DoP track opened at the PCM track's
// rate while outfmt was still DOP (it changes at the track start), so the buffering silence was
// DoP markers on the 0x69 DSD pattern, played as PCM: a full-scale-path square wave at Nyquist
// (~-27 dBFS) for the whole buffering. Played for real since (3): the DSD64 track, then the release.
static void a_play_from_idle_after_dop_buffers_in_pcm_silence(void) {
	fdev *d = add_dac();
	unsigned w;
	start(d->uid, "0:1", IDLE_MS, false, false);
	play_track(176400, DOP, 4000);            // DSD64 as DoP, to its end
	idle_release();                           // the DAC let go; the last track's rate and format stay
	CHECK(!device_open() && output.outfmt == DOP, "control: not released after DoP (open %d, outfmt %d)", device_open(),
		  output.outfmt);
	play_from_idle_fmt(44100, PCM, true);
	open_device();
	CHECK(device_open() && d->rate == 44100, "control: not opened at the track's 44100 (%.0f Hz)", d->rate);
	w = write_calls;
	run_ioproc();
	CHECK(write_calls > w && !output.ca_reopen, "control: the IOProc did not play the buffering");
	CHECK(frames_of(K_ZERO) == io_frames, "%u of %u frames DoP silence while the 44.1k track buffered: DoP silence at a PCM rate",
		  frames_of(K_DOPSIL), io_frames);
	stop();
}

// /code-review 2026-10-11 (3), finding 1: output_flush resets current_sample_rate to the default
// when the output is not open (error_opening, which the idle release sets) and leaves outfmt. A
// stop landing in a play from idle before the open was done (here inside it, while the DAC
// relocks) left the device at 44.1 kHz with outfmt still DOP, and _silence_fmt read "the device is
// at the current rate" as "outfmt plays here": DoP silence as PCM until the idle release, 30 s.
static void stop_now(void) {
	strm_q();
}
static void a_stop_inside_the_open_after_dop_leaves_pcm_silence(void) {
	fdev *d = add_dac();
	start(d->uid, "0:1", IDLE_MS, false, false);
	play_track(176400, DOP, 4000);
	idle_release();
	during_next_ioproc_create = stop_now;     // the user presses stop while the DAC relocks
	play_from_idle_fmt(44100, PCM, true);
	open_device();
	CHECK(device_open() && d->rate == 44100, "control: not opened at 44100 (%.0f Hz)", d->rate);
	CHECK(output.state == OUTPUT_STOPPED && output.current_sample_rate == 44100 && output.outfmt == DOP,
		  "control: not stopped with the rate reset and outfmt left (state %d, %u Hz, outfmt %d)", output.state,
		  output.current_sample_rate, output.outfmt);
	run_ioproc();
	CHECK(frames_of(K_ZERO) == io_frames, "%u of %u frames DoP silence at 44.1 kHz after the stop: a square wave at Nyquist",
		  frames_of(K_DOPSIL), io_frames);
	stop();
}

// the same with the stop before the monitor has seen the play (the decoder had not found the track
// either): the monitor opens for a stopped output, at the reset rate
static void a_stop_before_the_open_after_dop_leaves_pcm_silence(void) {
	fdev *d = add_dac();
	gate_monitor = true;
	start(d->uid, "0:1", IDLE_MS, false, false);
	play_track(176400, DOP, 4000);
	idle_release();
	play_from_idle_fmt(44100, PCM, false);    // the output comes on to buffer
	strm_q();                                 // and is stopped before the monitor's next look
	open_device();
	CHECK(device_open() && d->rate == 44100, "control: not opened at 44100 (%.0f Hz)", d->rate);
	run_ioproc();
	CHECK(frames_of(K_ZERO) == io_frames, "%u of %u frames DoP silence at 44.1 kHz after the stop", frames_of(K_DOPSIL),
		  io_frames);
	stop();
}

// pins upstream's DoP silence where it is DoP: at a DoP track's rate, after it ends, after a stop
// and in a pause inside one, the DAC is kept locked in DSD (dsd.c's pattern under DoP markers)
static void dop_silence_at_the_dop_rate_is_kept(void) {
	fdev *d = add_dac();
	unsigned t;
	start(d->uid, "0:1", IDLE_MS, false, false);
	play_track(176400, DOP, 4000);            // to its end: stopped, the device still at 176.4k
	CHECK(device_open() && d->rate == 176400, "control: not at 176400 (%.0f Hz)", d->rate);
	run_ioproc();
	CHECK(frames_of(K_DOPSIL) == io_frames, "%u of %u frames DoP silence after a DoP track ended at its rate",
		  frames_of(K_DOPSIL), io_frames);
	strm_q();
	run_ioproc();
	CHECK(frames_of(K_DOPSIL) == io_frames, "%u of %u frames DoP silence after a stop at the DoP rate", frames_of(K_DOPSIL),
		  io_frames);
	strm_s(1);
	LOCK;
	t = _decoder_starts(176400, DOP, 40000);
	UNLOCK;
	start_output();
	for (int i = 0; i < 1000 && trk[t].played < 2000; i++) tick();
	CHECK(trk[t].played >= 2000, "control: the second DoP track did not play");
	strm_p();
	run_ioproc();
	CHECK(frames_of(K_DOPSIL) == io_frames, "%u of %u frames DoP silence in a pause inside a DoP track", frames_of(K_DOPSIL),
		  io_frames);
	stop();
}

// LIVE TEST of 0.2.9, 2026-10-11 (output tap, FiiO): the IOProc's last call before the idle release
// closes the device was left zero, 512 frames of PCM after DoP silence at 176.4k, so a DoP DAC lost
// its lock just before the stream stopped. Upstream's PortAudio callback still calls _output_frames
// while off, which plays silence in the format of what played. After PCM: zeros, as before.
static void the_idle_release_keeps_the_silence_of_what_played_to_the_close(void) {
	fdev *d = add_dac();
	start(d->uid, "0:1", IDLE_MS, false, false);
	play_track(176400, DOP, 4000);            // to its end: stopped, the device still at 176.4k
	CHECK(device_open() && d->rate == 176400, "control: not at 176400 (%.0f Hz)", d->rate);
	advance_ms(IDLE_MS + 1000);
	controller();                             // the idle timeout
	CHECK(output_state_now() == OUTPUT_OFF && device_open(), "control: not off with the device still open");
	run_ioproc();                             // the call that asks for the close
	CHECK(frames_of(K_DOPSIL) == io_frames, "%u of %u frames DoP silence in the last call before the idle release "
		  "after DoP (%u zero)", frames_of(K_DOPSIL), io_frames, frames_of(K_ZERO));
	controller();
	CHECK(!device_open(), "control: the idle release did not close the device");

	play_track(44100, PCM, 4000);
	CHECK(device_open() && d->rate == 44100, "control: not at 44100 (%.0f Hz)", d->rate);
	advance_ms(IDLE_MS + 1000);
	controller();
	CHECK(output_state_now() == OUTPUT_OFF && device_open(), "control: not off with the device still open (PCM)");
	run_ioproc();
	CHECK(frames_of(K_ZERO) == io_frames, "%u of %u frames zero in the last call before the idle release after PCM",
		  frames_of(K_ZERO), io_frames);
	controller();
	CHECK(!device_open(), "control: the idle release did not close the device (PCM)");
	stop();
}

// The menu showed 176.4 kHz for DSD64: CoreAudio sees DoP as PCM at that rate, so the engine says
// what plays, from the track starts the IOProc took: nothing before any track, then one line per
// change of rate or format, including a format change alone at one rate (DSD256 converted to
// 352.8k PCM, then DSD128 as DoP at 352.8k).
static void what_plays_is_reported_once_per_change(void) {
	fdev *d = add_dac();
	d->rates[5] = 352800;
	d->nrates = 6;
	start(d->uid, "0:1", IDLE_MS, false, false);
	ca_report_format();
	// the device is closed here: no idle line at the start. Open before any track: the two tests below
	CHECK(nformats == 0, "a line at the start, with the device closed: '%s'", formats[0]);
	play_track(176400, DOP, 4000);
	ca_report_format();
	ca_report_format();
	CHECK(nformats == 1 && !strcmp(formats[0], "lyrionplay:format 176400 dop"), "DSD64: %u line(s), '%s'",
		  nformats, formats[0]);
	play_track(44100, PCM, 4000);
	ca_report_format();
	CHECK(nformats == 2 && !strcmp(formats[1], "lyrionplay:format 44100 pcm"), "44.1k: %u line(s), '%s'",
		  nformats, formats[1]);
	play_track(352800, PCM, 4000);
	ca_report_format();
	CHECK(nformats == 3 && !strcmp(formats[2], "lyrionplay:format 352800 pcm"), "352.8k PCM: %u line(s), '%s'",
		  nformats, formats[2]);
	play_track(352800, DOP, 4000);
	ca_report_format();
	CHECK(nformats == 4 && !strcmp(formats[3], "lyrionplay:format 352800 dop"), "DSD128 at the same rate: "
		  "%u line(s), '%s'", nformats, formats[3]);
	play_track(352800, DOP, 4000);
	ca_report_format();
	CHECK(nformats == 4, "the same again was said again (%u lines)", nformats);

	// gapless: the decoder is on the next track while this one plays, so what plays is the IOProc's
	// record, not the decoder's next_sample_rate / next_fmt
	unsigned a, b;
	strm_q();
	strm_s(1);
	LOCK;
	a = _decoder_starts(176400, DOP, 44100);  // DSD64, 1/4 s
	UNLOCK;
	start_output();
	for (int i = 0; i < 1000 && !trk[a].played; i++) {
		if (!device_open()) open_device();
		tick();
	}
	ca_report_format();
	CHECK(nformats == 5 && !strcmp(formats[4], "lyrionplay:format 176400 dop"), "DSD64 again: %u line(s), '%s'",
		  nformats, formats[4]);
	LOCK;
	b = _decoder_starts(44100, PCM, 4000);    // then 44.1k, gapless
	UNLOCK;
	decoder_done = true;
	CHECK(trk[a].played < trk[a].written, "control: DSD64 already over (%u/%u)", trk[a].played, trk[a].written);
	ca_report_format();
	CHECK(nformats == 5, "the decoder's next track was said while DSD64 played: '%s'", last_format());
	for (int i = 0; i < 20000 && trk[b].played < trk[b].written; i++) {
		if (!device_open()) open_device();
		tick();
	}
	ca_report_format();
	CHECK(nformats == 6 && !strcmp(formats[5], "lyrionplay:format 44100 pcm"), "44.1k after the gapless boundary: "
		  "%u line(s), '%s'", nformats, formats[5]);
	CHECK_FLUSHED();
	stop();
}

// /code-review 2026-10-12 (5), finding 3: until the IOProc takes a first track start, ca.track_rate is
// 0 while the device can be open, so nothing is said there ("lyrionplay:format 0 pcm" without the
// guard): the first line is the track's, at its start. With the device kept ("Release after" 0: the
// agent passes no -C) that is from the engine's start to the first track.
static void nothing_is_reported_while_a_kept_device_waits_for_a_first_track(void) {
	fdev *d = add_dac();
	start(d->uid, "0:1", 0, false, false);    // no -C: opened at the start, and kept
	CHECK(device_open(), "control: the device was not opened at the start");
	run_ioproc();
	ca_report_format();
	CHECK(nformats == 0, "a line with the device open before any track: '%s'", last_format());
	play_track(44100, PCM, 4000);
	ca_report_format();
	CHECK(nformats == 1 && !strcmp(formats[0], "lyrionplay:format 44100 pcm"), "the first track: %u line(s), '%s'",
		  nformats, last_format());
	stop();
}

// the same while the first play from idle buffers: the monitor has opened the device at the track's
// rate, and the track has not started
static void nothing_is_reported_while_a_first_play_from_idle_buffers(void) {
	fdev *d = add_dac();
	start(d->uid, "0:1", IDLE_MS, false, false);
	play_from_idle(48000, true);              // a 2 s threshold: one frame keeps it buffering
	WAIT_FOR(device_open());
	CHECK(device_open() && d->rate == 48000, "control: not open at 48000 (%.0f Hz)", d->rate);
	run_ioproc();
	CHECK(output_state_now() == OUTPUT_BUFFER && output.track_start, "control: the track started while buffering");
	ca_report_format();
	CHECK(nformats == 0, "a line while the first play buffers: '%s'", last_format());
	LOCK;
	output.state = OUTPUT_RUNNING;
	UNLOCK;
	run_ioproc();
	CHECK(!output.track_start, "control: the track start was not reached");
	ca_report_format();
	CHECK(nformats == 1 && !strcmp(formats[0], "lyrionplay:format 48000 pcm"), "the track start: %u line(s), '%s'",
		  nformats, last_format());
	stop();
}

// /code-review 2026-10-12, finding 3: the DAC keeps DoP's rate after the idle release, so the menu
// kept "DSD64 · DoP" there, and over another app's PCM at that rate. The release is said, once, and
// a play after it says what plays again, even the same DSD64.
static void the_idle_release_is_reported(void) {
	fdev *d = add_dac();
	start(d->uid, "0:1", IDLE_MS, false, false);
	play_track(176400, DOP, 4000);
	ca_report_format();
	CHECK(nformats == 1 && !strcmp(formats[0], "lyrionplay:format 176400 dop"), "DSD64: %u line(s), '%s'",
		  nformats, formats[0]);
	idle_release();
	CHECK(!device_open(), "control: the idle release did not close the device");
	ca_report_format();
	ca_report_format();
	CHECK(nformats == 2 && !strcmp(formats[1], "lyrionplay:format idle"), "the idle release: %u line(s), the last '%s'",
		  nformats, last_format());
	play_track(176400, DOP, 4000);
	ca_report_format();
	CHECK(nformats == 3 && !strcmp(formats[2], "lyrionplay:format 176400 dop"), "DSD64 after the release: %u line(s), "
		  "the last '%s'", nformats, last_format());
	CHECK_FLUSHED();                          // the idle line too
	stop();
}

// a play from idle into DoP opens at the DoP rate: its buffering is already DoP silence, so the DAC
// locks before the music, as upstream does on a device that stays at that rate
static void a_play_from_idle_into_dop_buffers_in_dop_silence(void) {
	fdev *d = add_dac();
	start(d->uid, "0:1", IDLE_MS, false, false);   // the last track was 44.1k PCM (none yet)
	play_from_idle_fmt(176400, DOP, true);
	open_device();
	CHECK(device_open() && d->rate == 176400, "control: not opened at the DoP rate (%.0f Hz)", d->rate);
	run_ioproc();
	CHECK(frames_of(K_DOPSIL) == io_frames, "%u of %u frames DoP silence while the DoP track buffered at its rate",
		  frames_of(K_DOPSIL), io_frames);
	stop();
}

// /code-review 2026-10-11 (2), finding 2: _silence_fmt took outfmt whenever the device was at the
// current rate, so a play from idle at the LAST track's rate in the other format buffered in the
// last track's format: DoP silence before a PCM track (here a 176.4k album after DSD64)
static void a_play_from_idle_after_dop_at_its_rate_buffers_in_pcm_silence(void) {
	fdev *d = add_dac();
	start(d->uid, "0:1", IDLE_MS, false, false);
	play_track(176400, DOP, 4000);
	idle_release();
	play_from_idle_fmt(176400, PCM, true);    // a 176.4k PCM album
	open_device();
	CHECK(device_open() && d->rate == 176400, "control: not opened at 176400 (%.0f Hz)", d->rate);
	run_ioproc();
	CHECK(frames_of(K_ZERO) == io_frames, "%u of %u frames DoP silence while a PCM track buffered: DoP silence before it",
		  frames_of(K_DOPSIL), io_frames);
	stop();
}

// the reverse: DSD64 from idle after a 176.4k PCM album buffered in PCM zeros, so the DAC locked to
// DSD only at the music
static void a_play_from_idle_into_dop_at_the_last_rate_buffers_in_dop_silence(void) {
	fdev *d = add_dac();
	start(d->uid, "0:1", IDLE_MS, false, false);
	play_track(176400, PCM, 4000);            // a 176.4k PCM album
	idle_release();
	play_from_idle_fmt(176400, DOP, true);
	open_device();
	CHECK(device_open() && d->rate == 176400 && d->rate_changes == 1, "control: not opened at 176400 with no switch (%.0f Hz, %u)",
		  d->rate, d->rate_changes);
	run_ioproc();
	CHECK(frames_of(K_DOPSIL) == io_frames, "%u of %u frames zeros, not DoP silence, while the DoP track buffered at the last rate",
		  frames_of(K_ZERO), io_frames);
	stop();
}

// the same on a synced start (LMS sync group: autostart 0, then strm u at a time): the output goes
// from off straight to waiting for the start time (OUTPUT_START_AT, never OUTPUT_BUFFER), and
// output.c plays silence through write_cb while it waits
static void a_synced_start_waits_in_the_pending_tracks_format(void) {
	fdev *d = add_dac();
	start(d->uid, "0:1", IDLE_MS, false, false);
	play_track(176400, DOP, 4000);            // DSD64 as DoP
	idle_release();
	strm_q();
	strm_s(1);                                // autostart 0: decoding starts, the output stays off
	LOCK;
	_decoder_starts(176400, PCM, 4000);       // a 176.4k PCM album, decoded while it waits
	UNLOCK;
	decoder_done = true;
	strm_u(gettime_ms() + 1000);
	open_device();
	CHECK(device_open() && d->rate == 176400, "control: not opened at 176400 (%.0f Hz)", d->rate);
	run_ioproc();
	CHECK(output.state == OUTPUT_START_AT, "control: not waiting to start (state %d)", output.state);
	CHECK(frames_of(K_ZERO) == io_frames, "%u of %u frames DoP silence while a synced PCM track waited to start",
		  frames_of(K_DOPSIL), io_frames);
	stop();
}

// pins the rate half of the rule _silence_fmt shares (_at_pending_rate, /code-review 2026-10-11 (2)
// finding 6): a decoder slower than the 150 ms wait leaves the device at the LAST track's rate
// while the pending DoP track buffers, and DoP silence there would be played as PCM
static void a_slow_decoder_into_dop_buffers_in_pcm_at_the_last_rate(void) {
	fdev *d = add_dac();
	start(d->uid, "0:1", IDLE_MS, false, false);   // the last track was 44.1k PCM (none yet)
	play_from_idle_fmt(176400, DOP, false);   // DSD64; the decoder has not found it yet
	open_device();
	CHECK(device_open() && d->rate == 44100, "control: opened at %.0f Hz, not the last rate 44100", d->rate);
	LOCK;
	_decoder_starts(176400, DOP, 1);          // found after the open, still buffering
	UNLOCK;
	run_ioproc();
	CHECK(!output.ca_reopen, "control: a reopen while it buffered");
	CHECK(frames_of(K_ZERO) == io_frames, "%u of %u frames DoP silence while buffering at 44.1k before a DoP track",
		  frames_of(K_DOPSIL), io_frames);
	stop();
}

// /code-review 2026-10-11 (2), finding 4: the fake played output.c's pause frames (the rate delay)
// without write_cb, so the silence format during a delay was never seen. Between two DoP tracks
// both halves must be DoP silence, or the DAC drops out of DSD mode inside the silence meant to
// cover its relock (DSD64 -> DSD128, gapless, "Silence on a rate change" 2000 ms)
static void the_rate_delay_between_dop_tracks_is_dop_silence(void) {
	fdev *d = add_dac();
	unsigned a, b, dop = 0, other = 0;
	bool between = false;
	d->rates[5] = 352800;                     // DSD128 as DoP
	d->nrates = 6;
	start_rate_delay = 2000;
	start(d->uid, "0:1", IDLE_MS, false, false);
	strm_q();
	strm_s(1);
	LOCK;
	a = _decoder_starts(176400, DOP, 44100);  // DSD64, 1/4 s
	UNLOCK;
	start_output();
	for (int i = 0; i < 1000 && !trk[a].played; i++) {
		if (!device_open()) open_device();
		tick();
	}
	LOCK;
	b = _decoder_starts(352800, DOP, 4000);   // then DSD128, gapless
	UNLOCK;
	decoder_done = true;
	for (int i = 0; i < 20000 && trk[b].played < trk[b].written; i++) {
		if (!device_open()) open_device();
		tick();
	}
	CHECK(trk[a].played == trk[a].written && trk[b].played == trk[b].written, "control: not both played (%u/%u, %u/%u)",
		  trk[a].played, trk[a].written, trk[b].played, trk[b].written);
	CHECK(d->rate == 352800, "control: at %.0f Hz, not 352800", d->rate);
	// every frame between DSD64's last and DSD128's first, but for the IOProc's unfilled rest of the
	// call that asked for the reopen (THE BOUNDARY AND THE REOPEN FLAG)
	for (unsigned i = 0; i < nsegs; i++) {
		struct seg *s = &segs[i];
		if (s->kind == K_DOP && s->track == a) {
			between = true;
			dop = other = 0;
		} else if (s->kind == K_DOP && s->track == b) {
			break;
		} else if (between) {
			if (s->kind == K_DOPSIL) dop += s->frames;
			else if (!(s->tail && ticks[s->tick].reopen)) other += s->frames;
		}
	}
	CHECK(dop > 0 && other == 0, "%u frames between the DoP tracks were not DoP silence (%u were)", other, dop);
	CHECK(fabs(silence_s - 2.0) < 0.01, "%.2f s of silence between them, not 2.00 (1 before the switch, 1 after)", silence_s);
	stop();
}

// /code-review 2026-10-11, finding 2: the mark that the open made the switch was set once, in the
// open; a stop or a new album while the first one buffers (strm q: output_flush clears the mark)
// left the device at the new rate with no mark, and the next start stretched the first half again
// (96k -> 44.1k: 2.18 s + 1 s)
static void the_rate_delay_is_not_stretched_after_a_flush_while_buffering(void) {
	fdev *d = add_dac();
	d->rate = 96000;
	start_rate_delay = 2000;
	start(d->uid, "0:1", 30, false, false);
	LOCK;
	output.current_sample_rate = 96000;       // the last track was 96 kHz
	UNLOCK;
	play_from_idle(44100, true);
	WAIT_FOR(d->started == 1);
	CHECK(d->started == 1 && d->rate == 44100, "control: not opened at the track's 44100 (%.0f Hz)", d->rate);
	run_ioproc();                             // buffering
	strm_q();                                  // the user picks another 44.1k album
	run_ioproc();
	play_from_idle(44100, true);              // its stream: same rate, the device stays open
	run_ioproc();
	CHECK(!output.ca_reopen && d->started == 1, "control: the device did not stay open at 44100");
	output.state = OUTPUT_RUNNING;
	CHECK(play_through_the_track_start() && !output.ca_reopen, "control: no clean track start");
	CHECK(fabs(silence_s - 1.0) < 0.01, "%.2f s of silence before the music, not the 1.00 s after the switch", silence_s);
	stop();
}

// /code-review 2026-10-11, finding 3: the mark was set in the open from the track it chose BEFORE
// its unlocked device calls. A stop meanwhile (strm q: output_flush clears the mark, empties the
// buffer, leaves track_start and the old rate) had it set again on relocking, by the flushed
// track; the next album at the last rate took no delay, so nothing took the mark, and a later
// gapless rate change skipped its silence before the switch
static void a_stop_during_the_open(void) {
	strm_q();
}
static void a_stop_during_the_open_leaves_no_rate_delay_mark(void) {
	fdev *d = add_dac();
	d->rate = 48000;
	start_rate_delay = 2000;
	start(d->uid, "0:1", 30, false, false);   // the last track was 44.1 kHz
	during_next_rate_change = a_stop_during_the_open;
	play_from_idle(96000, true);
	WAIT_FOR(d->started == 1);
	CHECK(d->started == 1 && d->rate == 96000, "control: not opened at 96000 (%.0f Hz)", d->rate);
	run_ioproc();
	LOCK;
	_decoder_finds(44100);                    // the next album, at the last track's 44.1 kHz
	output.state = OUTPUT_BUFFER;
	UNLOCK;
	run_ioproc();
	if (output.ca_reopen) {
		output.ca_reopen = false;
		reopen();
	}
	CHECK(d->rate == 44100, "control: at %.0f Hz for the 44.1k album", d->rate);
	output.state = OUTPUT_RUNNING;
	CHECK(play_through_the_track_start() && !output.ca_reopen && output.current_sample_rate == 44100,
		  "control: no clean start of the 44.1k album");
	silence_s = 0;
	LOCK;
	_decoder_finds(96000);                    // later, a gapless 44.1 -> 96 kHz boundary
	UNLOCK;
	CHECK(play_through_the_track_start() && output.ca_reopen, "control: no reopen at the boundary");
	CHECK(fabs(silence_s - 1.0) < 0.01, "%.2f s of silence before the switch, not 1.00", silence_s);
	stop();
}

// the same leftover track_start, from idle: a stop while an album buffered, the idle release, then
// a play. LMS flushes and starts the new stream, and the monitor saw the flushed track as the
// pending one: it opened at that track's rate without waiting, and the new track reopened
static void a_play_after_a_stop_while_buffering_opens_at_its_own_rate(void) {
	fdev *d = add_dac();
	usleep_div = 1;
	start(d->uid, "0:1", 30, false, false);
	LOCK;
	output.threshold = 20;
	_decoder_finds(96000);                    // an album that was stopped while it buffered:
	UNLOCK;
	strm_q();                                 // flushed (the output is off), its track_start and rate left
	start_output();                           // the next play; its decoder has not found the rate
	WAIT_FOR(atomic_load(&track_waits) >= 2 || d->started);
	CHECK(d->started == 0, "opened at %.0f Hz, the stopped album's rate, before the new track was found", d->rate);
	LOCK;
	_decoder_finds(48000);
	UNLOCK;
	WAIT_FOR(d->started == 1);
	CHECK(d->started == 1 && d->rate == 48000 && d->rate_changes == 1, "at %.0f Hz after %u changes, not 48000 after 1",
		  d->rate, d->rate_changes);
	stop();
}

// ---------------------------------------------------------------------------------------------
// A PAUSE LEAVES THE DEVICE ALONE (Simon, 2026-12-11: "stop LMS muting volume at pause/stop thats
// all it has to do")
//
// LMS, as 9.1 keeps a player's volume: Client::volume and Squeezebox2::volume (each an audg), the
// volume pref's change hook (Player.pm:75: a volume the user sets is sent twice, a fade's step once),
// mixerCommand, fade_volume and mute, and StreamingController's _Stream, _Pause, _Resume, _Stop and
// the sleep timer, each strm through the helpers above (process_strm's hooks, ca_lms_strm). And the
// agent's VolumePush: the Mac's moves taken to LMS. All on vt, a clock of its own in ms, with the
// engine's stopped and moved with it, so nothing depends on how fast the Mac runs the suite.

// the first failure only: a check made at every level would bury it under the rest
static bool no_checks;                     // the differential run: its device calls are what it is for
#define PCHECK(cond, ...) do { if (!failed && !no_checks) CHECK(cond, __VA_ARGS__); } while (0)

static struct {
	double volume;                         // prefs volume: below 0, muted
	bool mute;                             // prefs mute
	bool temp;                             // a temporary volume: what a fade sets
	double temp_volume;
	bool fixed;                            // digitalVolumeControl 0
	int balance;                           // -25..25; below 0 the right side is lower
	enum { LMS_STOPPED, LMS_PLAYING, LMS_PAUSED } mode;
	bool told;                             //   a pause: its strm p sent (a fade started meanwhile drops it)
	bool fading;                           // fade_volume at work
	double from, to, rate, at;             //   volumes; the rate is per ms
	uint64_t began, step;
	void (*faded)(void);
	uint64_t moved;                        // when its volume or mute, or the device's level, was last changed by the user
	double moved_from;                     //   and the volume before
} lms;

static fdev *dev;                          // the device being played to
static char trail[4096];                   // what has happened, for a failure
static bool loud_ok;                       // the device's own level was just moved by the user
static unsigned mutes;                     // ms the device has been muted for

static void said(const char *fmt, ...) {
	char line[160];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	size_t n = strlen(trail);
	if (n + strlen(line) + 32 < sizeof(trail)) snprintf(trail + n, sizeof(trail) - n, "%s%llu %s", n ? ", " : "", (unsigned long long)vt, line);
	if (getenv("VERBOSE")) fprintf(stderr, "  %7llu ms: %s\n", (unsigned long long)vt, line);
}

static unsigned max_of(unsigned a, unsigned b) { return a > b ? a : b; }
static float level_db(unsigned gain) { return gain ? 20 * log10f(gain / 65536.0f) : -INFINITY; }
// what is heard: the device's own volume and what the samples carry
static float heard_db(void) {
	unsigned soft = max_of(output.gainL, output.gainR);
	return dev->mute || !soft ? -INFINITY : dev->db + level_db(soft);
}

// Squeezebox2::getVolume with SqueezePlay's curve, then dBToFixed
static unsigned lms_gain_of(double v) {
	double db = v > 25 ? 37.0 / 75 * (v - 100) : 37.0 / 25 * v - 74, m = pow(10, db / 20);
	if (v <= 0) return 0;
	return db >= -30 && db <= 0 ? (unsigned)(m * 256 + 0.5) * 256 : (unsigned)(m * 65536 + 0.5);
}
static double lms_volume_now(void) { return lms.temp ? lms.temp_volume : lms.volume; }
static unsigned lms_level(void) { return lms.fixed ? FIXED_ONE : lms_gain_of(lms_volume_now()); }

// No louder than it was, or than LMS's level now is: a level, a strm or an open may never make a
// blip. For a time after the user moves LMS's volume, no louder than that volume or the one before.
// Where the device is where the Mac left it (put_lms_level's pair), LMS's level is its whole volume's.
static void check_not_loud(float before, const char *what) {
	float now = heard_db(), level = fmaxf(level_db(lms_level()), dev->db_min);
	if (loud_ok || ca.linear_volume) return;    // -X: the device's level is a linear scalar, not LMS's dB
	if (lms.moved && vt < lms.moved + 2000) {
		level = fmaxf(level, fmaxf(level_db(lms_gain_of(fabs(lms.volume))), level_db(lms_gain_of(fabs(lms.moved_from)))));
	}
	if (lv.pair_valid) level += 0.8f;
	PCHECK(now <= fmaxf(before, level) + 0.1f + dev->step, "%s: heard at %.1f dB, from %.1f dB with LMS at %.1f dB (%s)", what,
		   now, before, level, trail);
}

// --- the differential's older engine (diff_pause_volume.sh): given the levels the new one is to put on
// the device, by LMS's own commands (A PAUSE LEAVES THE DEVICE ALONE) and nothing else:
// - at LMS's pause or stop, the level the device had before LMS's fade goes back on it;
// - while LMS has it paused or stopped, LMS's 0 is not put on, nor the rest of a fade a stop came in;
// - a resume's fade up is not put on until it reaches the device's level (or by a volume set, one going
//   down, or LMS at 0);
// - the first level put on after levels were kept off unmutes a muted device
static struct {
	bool on;                               // this run is the older engine's, in the differential
	bool idle, fading_in, kept, tail, before_known;
	unsigned l, r, lms, prev, before_l, before_r;
	uint64_t at;                           // when LMS last sent a level (vt)
} em;
static void em_put(unsigned l, unsigned r) {   // the put-back: the device's level, LMS's last level unchanged
	AudioDeviceID d;
	LOCK;
	ca.last_left = em.l = l;
	ca.last_right = em.r = r;
	d = ca.dev;
	UNLOCK;
	if (d == kAudioObjectUnknown) d = find_device(output.device);
	if (d != kAudioObjectUnknown) apply_latest(d);
}
static void em_level(unsigned l, unsigned r) {
	unsigned g = max_of(l, r), d = max_of(em.l, em.r);
	bool twice = g == em.lms && vt == em.at;
	if (twice || vt - em.at >= 150 || g > em.lms + em.lms / 50) em.tail = false;
	em.lms = g;
	em.at = vt;
	if (em.fading_in && g > d && g - d <= d / 50) {
		l = em.l;
		r = em.r;
		g = d;
	}
	if (em.fading_in && (g >= d || twice || !g || g + em.prev / 50 < em.prev)) em.fading_in = false;
	if (em.fading_in || em.tail || (em.idle && !g && d)) {
		em.prev = g;
		em.kept = true;
		atomic_store(&vrec.lms, g ? 1 : 0);   // set_volume's note of LMS's level, as the new engine's
		return;
	}
	if (em.kept && atomic_load(&vrec.muted) == 1) lv.held_valid = false;
	em.kept = false;
	em.l = l;
	em.r = r;
	set_volume(l, r);
}
static void em_strm(char cmd, unsigned interval) {
	if (cmd == 'p' && interval) return;
	if (cmd == 's' || cmd == 'u') {
		em.idle = em.tail = false;
		em.before_known = false;
		em.prev = em.lms;
		em.fading_in = cmd == 'u' && em.prev < max_of(em.l, em.r);
		return;
	}
	em.tail = !em.idle && vt - em.at < 150;
	if (!em.idle && em.before_known && (em.before_l != em.l || em.before_r != em.r)) em_put(em.before_l, em.before_r);
	em.idle = true;
	em.fading_in = false;
	em.before_known = false;
}
static void em_fade_starts(void) {         // LMS's pause or sleep timer: the level before its fade
	em.before_known = true;
	em.before_l = em.l;
	em.before_r = em.r;
}

static void lms_audg(void) {
	float before = heard_db();
	unsigned g = lms_level(), l = lms.balance > 0 ? g * (25 - lms.balance) / 25 : g, r = lms.balance < 0 ? g * (25 + lms.balance) / 25 : g;
	output.volume_fixed = lms.fixed;       // process_audg
	if (em.on) em_level(l, r);
	else set_volume(l, r);
	if (!lms.fixed) check_not_loud(before, "a level from LMS");
}

static void lms_set_pref(double v);
static void client_volume(double v, bool temp) { // Squeezebox2::volume
	if (v > 100) v = 100;
	if (v < 0 && !lms.mute) v = 0;
	if (temp) {
		lms.temp = true;
		lms.temp_volume = v;
	} else {
		lms_set_pref(v);
		lms.temp = false;
	}
	lms_audg();
}
static void lms_set_pref(double v) {
	if (v == lms.volume) return;           // an unchanged pref runs no hook
	lms.volume = v;
	client_volume(v, false);
}

static void lms_fade_step(void) {          // Player::_fadeVolumeUpdate
	void (*faded)(void) = lms.faded;
	// the user changed the volume: Bug 9752, the callback is always called
	if (lms.at && lms.at != lms_volume_now()) {
		lms.fading = false;
		if (faded) faded();
		return;
	}
	lms.at = lms.from + (vt - lms.began) * lms.rate;
	if (!lms.rate || (lms.rate < 0 && lms.at < lms.to) || (lms.rate > 0 && lms.at > lms.to)) {
		client_volume(lms.to, true);
		lms.fading = false;
		if (faded) faded();
	} else {
		client_volume(lms.at, true);
		lms.step = vt + 50;
	}
}
// Player::fade_volume, over ms (below 0, down)
static void lms_fade(double ms, void (*faded)(void)) {
	double now = fabs(lms_volume_now()), saved = fabs(lms.volume), v = ms < 0 && now < saved ? now : saved;
	lms.fading = true;
	lms.from = ms > 0 ? 0 : v;
	lms.to = ms > 0 ? v : 0;
	lms.rate = v / ms;
	lms.began = vt;
	lms.faded = faded;
	if (!lms.rate) {
		lms.at = 0;
		lms_fade_step();
		return;
	}
	lms.at = lms.from + 0.001 * lms.rate;  // 1 us in, as the first step's own clock read is
	client_volume(lms.at, true);
	lms.step = vt + 50;
}

static void lms_volume(double v);
static void lms_muting(bool on);

// VolumePush.command, for each of the Mac's moves the engine reported
static void volume_push(void) {
	for (unsigned i = 0; i < nreports; i++) {
		float db;
		int muted, level, moved;
		if (sscanf(reports[i], "lyrionplay:volume %f %d %d %d", &db, &muted, &level, &moved) != 4) continue;
		if (muted) lms_muting(true);
		else if (level != 1 && !moved && lms.volume < 0) lms_muting(false);
		else lms_volume(agent_volume(db));
	}
	nreports = 0;
}

// one turn of slimproto's loop; the IOProc's reopen for an output gone off, and the monitor's for
// one come on (gated here, so it lands at one point of the clock)
static void slimproto_turn(void) {
	controller();
	if (dev->present && device_open() == (output_state_now() == OUTPUT_OFF)) {
		float before = heard_db();
		reopen();
		check_not_loud(before, "the device opened");
	}
}

static void run_ms(unsigned ms) {
	static uint64_t last;
	for (uint64_t end = vt + ms; vt < end; ) {
		last = vt++;
		advance_ms(1);
		if (lms.fading && vt >= lms.step) lms_fade_step();
		volume_push();
		loud_ok = false;
		if (vt / 100 != last / 100) slimproto_turn();
		if (dev->mute && !dev->user_muted) mutes++;   // the user's own mute is not the engine's
	}
}

// --- what a user, or a controller, does in LMS

static void lms_moved(void) {
	lms.moved = vt ? vt : 1;
	lms.moved_from = lms.volume;
}
static void lms_connects(void) {           // Slimproto.pm's hello: its volume, or a fade's temporary one
	client_volume(lms_volume_now(), lms.temp);
}
static void lms_volume(double v) {         // mixer volume N
	double old = lms.volume;
	lms_moved();
	if (lms.mute) {
		lms.mute = false;
		old = 0;
	}
	if (lms.temp && lms.temp_volume == 0 && old > 0) lms_set_pref(v);
	else client_volume(v, false);
}
static void lms_muted(void) {              // Player::mute
	double v = lms.volume;
	if (v < 0 && lms.mute) {
		client_volume(0, false);
	} else {
		v = -v;
		client_volume(v, false);
	}
	lms_set_pref(v);
}
static void lms_muting(bool on) {          // mixer muting 0|1
	if (on == lms.mute) return;
	lms_moved();
	lms.mute = on;
	lms_fade(on ? -312.5 : 312.5, lms_muted);
}
static void output_runs(void) {            // strm u, or a track started
	decoder_done = false;
	strm_u(0);
}
static void lms_play(void) {               // a track from stopped: _Stream, then Squeezebox::play
	strm_q();
	lms.mode = LMS_STOPPED;
	client_volume(fabs(lms.volume), false);
	strm_s(0);
	lms.mode = LMS_PLAYING;
	client_volume(lms_volume_now(), lms.temp);
	output_runs();
}
static void lms_next_track(void) {         // the next one, gapless: Squeezebox::play only
	if (lms.mode == LMS_PLAYING) client_volume(lms_volume_now(), lms.temp);
}
static void lms_paused(void) {
	if (lms.mode == LMS_PAUSED) {
		lms.told = true;
		strm_p();
	}
}
static void lms_pauses(void) {             // _Pause
	if (lms.mode != LMS_PLAYING) return;
	lms.mode = LMS_PAUSED;
	lms.told = false;
	em_fade_starts();
	lms_fade(-312.5, lms_paused);
}
static void lms_resumes(void) {            // _Resume
	if (lms.mode != LMS_PAUSED) return;
	lms.mode = LMS_PLAYING;
	client_volume(0, true);
	if (lms.volume > 0 && !lms.fixed && !ca.fixed) {   // Fixed: LMS's level is never heard (FIXED HOLDS THE LMS VOLUME)
		// a DAC with no mute control: LMS's 0 on it is its minimum (MUTE HAS A WRITER ONLY WITHOUT A MUTE CONTROL)
		PCHECK(isinf(heard_db()) || (!dev->mute_ctl && heard_db() <= dev->db_min + 0.1f), "a resume starts at %.1f dB, not "
			   "silent (%s)", heard_db(), trail);
	}
	output_runs();
	lms_fade(312.5, NULL);
}
static void lms_stops(void) {
	lms.mode = LMS_STOPPED;
	strm_q();
}
static void lms_powers_off(void) {         // power 0, after a stop: aude
	LOCK;
	output.state = OUTPUT_OFF;
	UNLOCK;
}
static void lms_sleeps(unsigned ms) {      // _sleepStartFade, then _sleepPowerOff
	if (lms.mode != LMS_PLAYING) return;
	em_fade_starts();
	lms_fade(-(double)ms, NULL);
	run_ms(ms);                            // the fade ends as the power-off comes (sleepCommand)
	lms_stops();
	lms_powers_off();
}

// the Mac's volume keys and slider; the slider unmutes
static void mac_level(float db) {
	loud_ok = true;
	lms_moved();
	if (dev->mute_ctl && dev->mute) {
		pthread_mutex_lock(&hal);
		dev->mute = 0;
		dev->user_muted = false;
		dev->db = quantise(dev, db);
		pthread_mutex_unlock(&hal);
		notify(dev->id, kAudioDevicePropertyMute);
		notify(dev->id, kAudioDevicePropertyVolumeScalar);
	} else {
		user_set_db(dev, db);
	}
}
static void mac_mute(bool on) {
	loud_ok = true;
	lms_moved();
	user_set_mute(dev, on);
}

// a player at LMS volume `volume` (below 0, muted), on `d`: the output on, nothing sent yet; the engine
// starts as it does, with nothing streamed
static void lms_player_on(fdev *d, const char *params, double volume, bool hw, bool linear) {
	dev = d;
	clock_stopped = fake_clock_ns(CLOCK_UPTIME_RAW);
	gate_monitor = true;
	start_idle = true;
	lms.volume = volume;
	lms.mute = volume < 0;
	start(d->uid, params, IDLE_MS, hw, linear);
	LOCK;                                     // with -C it starts off, with the device closed
	output.state = OUTPUT_STOPPED;
	output.stop_time = gettime_ms();
	_ca_open();
	UNLOCK;
}
static void lms_player(fdev *d, const char *params, double volume) { lms_player_on(d, params, volume, true, false); }
// the player connected, at its volume, and playing
static void lms_player_plays(fdev *d, const char *params, double volume) {
	lms_player(d, params, volume);
	lms_connects();
	run_ms(100);
	lms_play();
	run_ms(1000);
}

// What is heard is LMS's level: within the device's steps; within LMS's steps where the device is where
// the Mac left it (put_lms_level's pair); and where LMS's level is below the device's range, as low as
// that goes (as before)
static void check_heard(const char *what) {
	unsigned g = lms_level();
	float want = level_db(g), is = heard_db(), tol = 0.3f + dev->step / 2;
	if (lv.pair_valid && lv.pair.gain == g) tol += 0.8f;
	if (!g) {
		PCHECK(isinf(is) || (!dev->mute_ctl && is <= dev->db_min + tol), "%s: heard at %.2f dB, LMS is silent (device %.2f dB, "
			   "mute %u, samples %u) (%s)", what, is, dev->db, dev->mute, output.gainL, trail);
	} else if (want < dev->db_min) {
		PCHECK(is <= dev->db_min + tol && is >= want - tol, "%s: heard at %.2f dB, LMS at %.2f dB, below the device's %.2f dB (%s)",
			   what, is, want, dev->db_min, trail);
	} else {
		PCHECK(fabsf(is - want) <= tol, "%s: heard at %.2f dB, LMS is at %.2f dB (device %.2f dB, mute %u, samples %u) (%s)", what,
			   is, want, dev->db, dev->mute, output.gainL, trail);
	}
}
static unsigned writes_at;
static void unmoved_from_here(void) {
	writes_at = dev->vol_writes;
	mutes = 0;
}
static void check_untouched(const char *what) {
	CHECK(dev->vol_writes == writes_at && !mutes, "%s: %u write(s) to the device's volume, muted for %u ms: it is at %.2f dB, mute %u",
		  what, dev->vol_writes - writes_at, mutes, dev->db, dev->mute);
}
static void check_device(const char *what, float db, unsigned soft) {
	CHECK(fabsf(dev->db - db) < 0.03f && !dev->mute && output.gainL == soft && output.gainR == soft,
		  "%s: the device at %.2f dB, mute %u, samples %u/%u, not %.2f dB, unmuted, %u", what, dev->db, dev->mute, output.gainL,
		  output.gainR, db, soft);
}
// the fade LMS is at, every 50 ms (its first step is LMS's volume still)
static void check_fade(const char *what, unsigned ms) {
	run_ms(15);
	for (unsigned i = 0; i < ms / 50; i++) {
		check_heard(what);
		run_ms(50);
	}
	check_heard(what);
}
#define VOL_DB(v) level_db(lms_gain_of(v))

// pins Simon's ask: after LMS's pause the device is back at its level, unmuted, shared or exclusive,
// and stays there through the idle release and the engine's end; LMS's fade is heard as before
static void a_pause(const char *params, bool exclusive) {
	fdev *d = add_speakers();
	lms_player_plays(d, params, 40);
	check_device("control: playing at LMS's 40", VOL_DB(40), FIXED_ONE);
	CHECK((d->hog == getpid()) == exclusive, "control: exclusive access");
	lms_pauses();
	check_fade("the pause's fade", 400);
	CHECK(output_state_now() == OUTPUT_STOPPED && !lms.fading, "control: not paused");
	check_device("paused", VOL_DB(40), 0);
	unmoved_from_here();
	run_ms(IDLE_MS + 1000);
	CHECK(!device_open() && d->hog == -1, "control: the device was not given back");
	check_untouched("the idle release");
	check_device("released", VOL_DB(40), 0);
	stop();
	check_untouched("the engine's end");
}
static void a_pause_puts_the_device_back(void) { a_pause("0:0", false); }
static void a_pause_in_exclusive_mode_puts_the_device_back(void) { a_pause("0:1", true); }

// pins: a resume leaves the device alone, from silence (lms_resumes checks that) up to LMS's volume in
// the samples, at full scale again at its end; also after the idle release, where the device is opened
// part of the way up (_ca_open takes the samples' gain)
static void a_resume(unsigned paused_ms) {
	fdev *d = add_speakers();
	lms_player_plays(d, "0:1", 40);
	lms_pauses();
	run_ms(paused_ms);
	unmoved_from_here();
	CHECK(device_open() == (paused_ms < IDLE_MS), "control: the device");
	lms_resumes();
	for (int i = 0; i < 200 && !device_open(); i++) run_ms(1);
	CHECK(device_open() && heard_db() < -40, "the device opened with %.1f dB heard, LMS at %.1f dB", heard_db(),
		  level_db(lms_level()));
	check_fade("the resume's fade", 400);
	run_ms(1000);
	check_untouched("the resume");
	check_device("resumed", VOL_DB(40), FIXED_ONE);
	stop();
}
static void a_resume_leaves_the_device_alone(void) { a_resume(1000); }
static void a_resume_after_the_idle_release_starts_silent(void) { a_resume(IDLE_MS + 1000); }

// pins: a stop (no fade), a play after one, a stop from a pause, and the sleep timer's fade (20 s
// here, on the device as before), whose stop puts the device back, and its power-off
static void a_stop_or_the_sleep_timer_puts_the_device_back(void) {
	fdev *d = add_speakers();
	lms_player_plays(d, "0:0", 40);
	unmoved_from_here();
	lms_stops();
	run_ms(1000);
	lms_play();
	run_ms(500);
	check_untouched("a stop and a play");
	check_device("played after a stop", VOL_DB(40), FIXED_ONE);
	lms_pauses();
	run_ms(1000);
	unmoved_from_here();
	lms_stops();                              // from a pause: LMS's level is still the fade's 0
	run_ms(1000);
	lms_play();
	run_ms(500);
	check_untouched("a stop from a pause, and a play");
	check_device("played after a pause and a stop", VOL_DB(40), FIXED_ONE);
	em_fade_starts();
	lms_fade(-20000, NULL);                   // the sleep timer
	for (int i = 0; i < 19; i++) {
		run_ms(i ? 1000 : 1015);
		check_heard("the sleep timer's fade");
	}
	run_ms(985);                              // the fade ends as the power-off comes (sleepCommand)
	CHECK(d->db < -60, "control: the sleep timer's fade is at %.2f dB at its end", d->db);
	lms_stops();
	lms_powers_off();
	check_device("the sleep timer's stop", VOL_DB(40), 0);
	unmoved_from_here();
	run_ms(5000);
	CHECK(!device_open(), "control: the power-off did not close the device");
	check_untouched("the power-off");
	lms_play();
	run_ms(1000);
	check_untouched("a play after the sleep timer");
	check_device("played", VOL_DB(40), FIXED_ONE);
	stop();
}

// pins: LMS's mute and unmute while playing are the device's, fades and all, as before, and a pause
// keeps it muted. In a pause, LMS's mute or 0 is kept off the device (the samples carry it) and
// reaches it when the music starts; a volume above 0 is the device's, as before
static void a_mute_in_lms(void) {
	fdev *d = add_speakers();
	lms_player_plays(d, "0:0", 40);
	lms_muting(true);
	run_ms(160);
	CHECK(d->db < -32 && d->db > -60 && !d->mute && output.gainL == FIXED_ONE,
		  "muting: the device at %.2f dB, mute %u, samples %u: the fade is not on it", d->db, d->mute, output.gainL);
	run_ms(500);
	CHECK(d->mute, "muted in LMS: the device is not");
	lms_pauses();
	run_ms(1000);
	CHECK(d->mute, "a pause, muted in LMS: the device was unmuted");
	lms_resumes();                            // _Resume fades up to the volume, muted or not
	run_ms(1000);
	check_heard("resumed, muted in LMS");
	lms_muting(false);
	run_ms(1000);
	check_device("unmuted in LMS", VOL_DB(40), FIXED_ONE);
	lms_pauses();
	run_ms(1000);
	unmoved_from_here();
	lms_muting(true);
	run_ms(1000);
	check_untouched("a mute in a pause");
	check_heard("muted in a pause");
	lms_muting(false);                        // its fade up is the device's, as before
	run_ms(1000);
	check_device("unmuted in a pause", VOL_DB(40), FIXED_ONE);
	unmoved_from_here();
	lms_volume(0);
	run_ms(500);
	check_untouched("LMS at 0 in a pause");
	check_heard("at 0 in a pause");
	lms_resumes();
	run_ms(1000);
	CHECK(d->mute, "LMS at 0, resumed: the device is not muted");
	lms_volume(40);
	run_ms(500);
	check_device("back at 40", VOL_DB(40), FIXED_ONE);
	lms_pauses();
	run_ms(1000);
	lms_volume(0);
	run_ms(500);
	lms.mode = LMS_PLAYING;                   // _Resume, its two 0s apart (a busy LMS, a slow network)
	client_volume(0, true);
	output_runs();
	run_ms(50);
	lms_fade(312.5, NULL);
	run_ms(500);
	CHECK(d->mute, "LMS at 0, resumed, its 0s apart: the device is not muted");
	lms_volume(40);
	run_ms(500);
	check_device("back at 40 again", VOL_DB(40), FIXED_ONE);
	lms_pauses();
	run_ms(1000);
	lms_volume(0);
	run_ms(500);
	lms_play();
	run_ms(500);
	CHECK(d->mute, "LMS at 0, played: the device is not muted");
	stop();
}

// pins: a mute of a synced group, from another of its players, while playing: the device fades and is
// muted, as before
static void a_groups_mute_reaches_the_device(void) {
	fdev *d = add_speakers();
	lms_player_plays(d, "0:0", 40);
	lms_fade(-312.5, lms_muted);              // fade_volume(..., \&_mixer_mute), its mute not set
	run_ms(1000);
	CHECK(d->mute && lms.volume <= 0, "the group's mute left the device unmuted (LMS's volume %g)", lms.volume);
	stop();
}

// pins: LMS's volume moved in a pause is the device's, and the resume ends at it; one moved in a resume's
// fade (sent twice, a step once), down or up past the device's level, goes on the device, and the
// samples are back at full scale
static void lms_volume_in_a_pause_is_the_devices(void) {
	fdev *d = add_speakers();
	lms_player_plays(d, "0:0", 40);
	lms_pauses();
	run_ms(1000);
	lms_volume(60);
	run_ms(50);
	check_device("LMS's 60 in a pause", VOL_DB(60), FIXED_ONE);
	unmoved_from_here();
	lms_resumes();
	check_fade("the resume's fade", 400);
	run_ms(500);
	check_untouched("the resume");
	check_device("resumed at 60", VOL_DB(60), FIXED_ONE);
	for (double v = 33; v <= 70; v += 37) {
		lms_pauses();
		run_ms(1000);
		lms_resumes();
		run_ms(130);
		lms_volume(v);                        // in the fade: LMS stops it
		check_heard("a move in the resume's fade");
		run_ms(1000);
		check_device("moved in the resume's fade", VOL_DB(v), FIXED_ONE);
	}
	lms_pauses();
	run_ms(1000);
	lms_resumes();
	run_ms(130);
	set_volume(lms_gain_of(10), lms_gain_of(10)); // a lower level, sent once (not by LMS's model)
	check_device("a lower level in the resume's fade", VOL_DB(10), FIXED_ONE);
	stop();
}

// pins: LMS's volume moved in a resume's fade is not heard at the device's old, louder level as the
// device goes to it: the samples come back to full scale after it
static float heard_before;
static void as_the_device_moves(void) {
	CHECK(heard_db() <= fmaxf(level_db(lms_level()), heard_before) + 0.3f, "as the device goes to %.2f dB: heard at %.1f dB, "
		  "LMS at %.1f dB", level_being_set, heard_db(), level_db(lms_level()));
}
static void a_volume_in_a_resumes_fade_makes_no_blip(void) {
	fdev *d = add_speakers();
	lms_player_plays(d, "0:0", 60);
	lms_pauses();
	run_ms(1000);
	lms_resumes();
	run_ms(130);
	heard_before = heard_db();
	during_next_level_change = as_the_device_moves;
	lms_volume(33);
	CHECK(!during_next_level_change, "control: LMS's 33 was not put on the device");
	run_ms(1000);
	check_device("moved in the resume's fade", VOL_DB(33), FIXED_ONE);
	stop();
}

// pins: a resume's fade that passes -30 dB, where LMS's gains fall by 1% (dBToFixed: 39.1 is 2062, 39.3 and
// 40 are 2048), is not taken for a volume moved: at the device's level it ends there, and part of the
// way up to a louder one it goes on
static void a_resume_by_hand(const double *volumes, unsigned n) { // LMS's fade at these volumes, 50 ms apart
	lms.mode = LMS_PLAYING;
	client_volume(0, true);
	output_runs();
	for (unsigned i = 0; i < n; i++) {
		set_volume(lms_gain_of(volumes[i]), lms_gain_of(volumes[i]));
		run_ms(50);
	}
	run_ms(500);
}
static void a_resumes_fade_past_lms_level_dip(void) {
	fdev *d = add_speakers();
	CHECK(lms_gain_of(39.1) > lms_gain_of(39.3) && lms_gain_of(39.3) == lms_gain_of(40), "control: LMS's gains for 39.1, 39.3 "
		  "and 40: %u, %u, %u", lms_gain_of(39.1), lms_gain_of(39.3), lms_gain_of(40));
	lms_player_plays(d, "0:0", 40);
	lms_pauses();
	run_ms(1000);
	unmoved_from_here();
	a_resume_by_hand((const double[]){ 13, 26, 39.1, 40 }, 4);
	check_untouched("a resume to 40 past 39.1");
	check_device("resumed at 40", VOL_DB(40), FIXED_ONE);
	lms_volume(60);
	run_ms(1000);
	lms_pauses();
	run_ms(1000);
	unmoved_from_here();
	a_resume_by_hand((const double[]){ 20, 39.1, 39.3, 50, 60 }, 5);
	check_untouched("a resume to 60 past 39.1 and 39.3");
	check_device("resumed at 60", VOL_DB(60), FIXED_ONE);
	stop();
}

// pins: a volume set just before a pause is the one put back; a stop in the pause's fade puts it back
// too, and the fade's steps LMS goes on sending after the stop stay off the device
static void volume_then_a_pause_or_a_stop(unsigned takes_ms) {
	fdev *d = add_speakers();
	lms_player_plays(d, "0:0", 40);
	level_takes_ms = takes_ms;
	lms_volume(60);
	lms_pauses();
	run_ms(1000);
	check_device("60, then a pause", VOL_DB(60), 0);
	lms_resumes();
	run_ms(1000);
	lms_volume(33);
	run_ms(1000);
	lms_pauses();
	run_ms(130);
	lms_stops();
	run_ms(1000);
	CHECK(!lms.fading, "control: LMS's fade did not go on to its end");
	check_device("a stop in the pause's fade", VOL_DB(33), 0);
	unmoved_from_here();
	lms_play();
	run_ms(1000);
	check_untouched("played");
	check_device("played", VOL_DB(33), FIXED_ONE);
	level_takes_ms = 0;
	stop();
}
static void a_volume_then_a_pause_or_a_stop(void) { volume_then_a_pause_or_a_stop(0); }
static void a_volume_then_a_pause_on_a_slow_device(void) { volume_then_a_pause_or_a_stop(8); }

// pins: the Mac's slider and mute in a pause are LMS's, as ever, and the device stays where the Mac put
// it; the resume ends there
static void the_macs_keys_in_a_pause(void) {
	fdev *d = add_speakers();
	lms_player_plays(d, "0:0", 40);
	lms_pauses();
	run_ms(1000);
	unmoved_from_here();
	mac_level(-25.3f);
	run_ms(500);
	CHECK(lms.volume == 49, "the Mac's -25.3 dB in a pause: LMS is at %g, not 49", lms.volume);
	lms_resumes();
	run_ms(1000);
	check_untouched("the Mac's move and the resume");
	check_device("resumed", -25.3f, FIXED_ONE);
	lms_pauses();
	run_ms(1000);
	mac_mute(1);
	run_ms(1000);
	CHECK(lms.volume < 0 && d->mute, "the Mac's mute in a pause: LMS at %g, the device's mute %u", lms.volume, d->mute);
	mac_mute(0);
	run_ms(1000);
	CHECK(lms.volume == 49 && !d->mute, "the Mac's unmute: LMS at %g, the device's mute %u", lms.volume, d->mute);
	stop();
}

// pins: the Mac's mute key in a pause mutes LMS, whose resume fades up to its volume all the same
// (_Resume). In 0.5.5 those levels unmuted the device; kept off it now, the one that ends the fade does
// (put on, though the device was given that level before)
static void the_macs_mute_then_a_resume_unmutes_as_before(void) {
	fdev *d = add_speakers();
	lms_player_plays(d, "0:0", 40);
	lms_pauses();
	run_ms(2000);
	mac_mute(true);
	run_ms(20);
	CHECK(lms.mute && lms.volume < 0, "control: LMS is not muted (%g, %d)", lms.volume, lms.mute);
	lms_resumes();
	run_ms(2000);
	CHECK(lms.mute && lms_level() == lms_gain_of(-lms.volume), "control: LMS's resume is at %u, mute %d", lms_level(), lms.mute);
	check_heard("resumed after the Mac's mute");
	CHECK(!d->mute, "resumed after the Mac's mute: the device is muted");
	stop();
}

// pins: an engine started while LMS is paused (the output changed, a setting saved) does not mute the
// device: LMS's 0 is the samples', and the device keeps its level. At LMS's level (the same device,
// put back at the pause), the resume is in the samples; at a level of its own (another device), the
// resume's fade goes on it, as before; either way it ends at LMS's level, the samples at full scale
static void an_engine_start_in_a_pause(float db, bool lms_level_on_it) {
	fdev *d = add_speakers();
	d->db = db;
	lms.mode = LMS_PAUSED;
	lms.temp = true;                          // its fade's 0
	lms_player(d, "0:0", 40);
	unmoved_from_here();
	lms_connects();
	run_ms(500);
	check_untouched("a connect in a pause");
	CHECK(!output.gainL, "a connect in a pause: the samples at %u", output.gainL);
	lms_resumes();
	check_fade("the resume's fade", 400);
	run_ms(500);
	if (lms_level_on_it) CHECK(d->vol_writes - writes_at <= 2 && !mutes, "the resume: %u write(s), muted for %u ms",
							   d->vol_writes - writes_at, mutes);
	check_device("resumed", VOL_DB(40), FIXED_ONE);
	lms_stops();
	run_ms(1000);
	check_device("stopped", VOL_DB(40), FIXED_ONE);
	stop();
}
static void an_engine_start_in_a_pause_does_not_mute(void) { an_engine_start_in_a_pause(VOL_DB(40), true); }
static void an_engine_start_in_a_pause_on_another_level(void) { an_engine_start_in_a_pause(-20, false); }

// pins: a new track chosen in a pause (strm q, LMS's volume, strm s) leaves the device alone; a synced
// player's short pause (strm p with an interval) is not LMS's: LMS's 0 then is the device's, as before
static void a_jump_or_a_synced_pause(void) {
	fdev *d = add_speakers();
	lms_player_plays(d, "0:0", 40);
	lms_pauses();
	run_ms(1000);
	unmoved_from_here();
	lms_play();
	run_ms(1000);
	check_untouched("a jump in a pause");
	check_device("played", VOL_DB(40), FIXED_ONE);
	ca_lms_strm('p', 500);
	run_ms(1000);
	lms_volume(0);
	run_ms(500);
	CHECK(d->mute, "LMS at 0 after a synced pause: the device is not muted");
	lms_volume(40);
	run_ms(500);
	check_device("back at 40", VOL_DB(40), FIXED_ONE);
	stop();
}

// pins: LMS pausing in a resume's fade: the fade going down is the device's, and the device is put back
// at its level
static void a_pause_in_a_resumes_fade(void) {
	fdev *d = add_speakers();
	lms_player_plays(d, "0:0", 40);
	lms_pauses();
	run_ms(1000);
	lms_resumes();
	run_ms(130);
	lms_pauses();
	check_fade("the pause's fade", 400);
	run_ms(500);
	check_device("paused", VOL_DB(40), 0);
	lms_resumes();
	run_ms(1000);
	check_device("resumed", VOL_DB(40), FIXED_ONE);
	stop();
}

// pins: LMS's balance, one side's gain below the other's, is the device's: put back as it was at a
// pause, and a resume's fade in the samples is not counted twice
static void lms_balance_is_kept(void) {
	fdev *d = add_melomania();
	lms.balance = -10;                        // the right at 15/25
	lms_player_plays(d, "0:0", 40);
	CHECK(ca.last_left == 2048 && ca.last_right == 1228, "control: %u/%u", ca.last_left, ca.last_right);
	lms_pauses();
	run_ms(1000);
	CHECK(ca.last_left == 2048 && ca.last_right == 1228 && !output.gainL && !output.gainR, "paused: %u/%u, samples %u/%u",
		  ca.last_left, ca.last_right, output.gainL, output.gainR);
	unmoved_from_here();
	lms_resumes();
	run_ms(160);
	CHECK(output.gainL == output.gainR && output.gainL && output.gainL < FIXED_ONE, "the fade's samples: %u/%u", output.gainL,
		  output.gainR);
	run_ms(1000);
	check_untouched("the resume");
	CHECK(ca.last_left == 2048 && ca.last_right == 1228 && output.gainL == FIXED_ONE, "resumed: %u/%u, samples %u", ca.last_left,
		  ca.last_right, output.gainL);
	stop();
}

// pins: where LMS's volume is not the device's own, all is as before: software volume (and a DAC with
// no volume control) carries LMS's level in the samples, so a pause is silence in them; Fixed and
// LMS's "fixed at 100%" never touch the device. -X puts LMS's level on the device as a linear scalar:
// a pause puts it back there too
enum { AS_SOFTWARE, AS_NO_CONTROL, AS_LINEAR, AS_FIXED, AS_LMS_FIXED };
static void as_before(int kind) {
	fdev *d = kind == AS_NO_CONTROL ? add_dac() : add_speakers();
	lms.fixed = kind == AS_LMS_FIXED;
	lms_player_on(d, kind == AS_FIXED ? "0:0:1:-30" : "0:0", 40, kind != AS_SOFTWARE, kind == AS_LINEAR);
	lms_connects();
	run_ms(100);
	lms_play();
	run_ms(1000);
	unsigned playing = output.gainL;
	float db = d->db;
	unmoved_from_here();
	lms_pauses();
	run_ms(1000);
	switch (kind) {
	case AS_SOFTWARE:
	case AS_NO_CONTROL:
		CHECK(!output.gainL && d->vol_writes == writes_at, "software volume, paused: samples %u, %u write(s)", output.gainL,
			  d->vol_writes - writes_at);
		break;
	case AS_LINEAR:
		CHECK(!d->mute && fabsf(d->db - db) < 0.01f && !output.gainL, "-X, paused: the device at %.2f dB, mute %u, samples %u, "
			  "not back at %.2f dB", d->db, d->mute, output.gainL, db);
		break;
	default:
		check_untouched("paused");
		CHECK(output.gainL == playing, "paused: samples %u, not %u", output.gainL, playing);
	}
	lms_resumes();
	run_ms(1000);
	CHECK(output.gainL == playing, "resumed: samples %u, not %u", output.gainL, playing);
	if (kind == AS_FIXED || kind == AS_LMS_FIXED) check_untouched("resumed");
	stop();
}
static void software_volume_as_before(void) { as_before(AS_SOFTWARE); }
static void a_dac_with_no_volume_control_as_before(void) { as_before(AS_NO_CONTROL); }
static void linear_volume_a_pause_puts_the_device_back(void) { as_before(AS_LINEAR); }
static void fixed_as_before(void) { as_before(AS_FIXED); }
static void lms_fixed_at_100_as_before(void) { as_before(AS_LMS_FIXED); }

// --- the pause matrix: what LMS, the user and the Mac do, at random, on three devices, shared and
// exclusive, from playing, paused, stopped and muted. What must hold (pm_run, pm_rest): never louder
// than before or than LMS's level; a resume from silence; while LMS's own volume stands, a pause, stop
// or the sleep timer leaves the device at its level, unmuted (the sleep timer's 0 for its last 0.1 s,
// as before), and a resume, play, reconnect, rest or idle release does not touch it; at rest what is
// heard is LMS's level, at full scale in the samples when that is LMS's volume, the device muted when
// LMS is at 0 and playing. And the differential run (diff_pause_volume.sh): the same, with no checks,
// its device calls written out to compare with an older engine's (em)

enum { PM_PAUSE, PM_RESUME, PM_STOP, PM_PLAY, PM_NEXT, PM_VOLUME, PM_MUTE, PM_UNMUTE, PM_MAC_LEVEL, PM_MAC_MUTE,
	   PM_MAC_UNMUTE, PM_SLEEP, PM_CONNECT, PM_GROUP_MUTE, PM_REST, PM_LONG, PM_NOPS };
static const struct { const char *name; unsigned weight; } pm_ops[PM_NOPS] = {
	{ "pause", 5 }, { "resume", 5 }, { "stop", 1 }, { "play", 2 }, { "next track", 1 }, { "volume", 3 },
	{ "mute", 1 }, { "unmute", 1 }, { "Mac level", 2 }, { "Mac mute", 1 }, { "Mac unmute", 1 }, { "sleep timer", 1 },
	{ "reconnect", 1 }, { "group mute", 1 }, { "rest", 2 }, { "idle release", 1 },
};
#define PM_DEVS 3
static const char *pm_dev_name[PM_DEVS] = { "speakers", "Melomania", "a DAC in 2 dB steps with no mute" };
#define PM_STARTS 4
static const char *pm_start_name[PM_STARTS] = { "playing", "paused", "stopped", "muted" };
#define PM_SEEDS 60
#define PM_DIFF_SEEDS 20
#define PM_LEN 16                          // what is done in one scenario
#define PM_MATRIX_N (PM_DEVS * 2 * PM_STARTS * PM_SEEDS)
#define PM_DIFF_N (PM_DEVS * 2 * PM_STARTS * PM_DIFF_SEEDS)

struct pm { unsigned dev, exclusive, start, seed; bool diff; };

static struct pm pm_scenario(unsigned i, bool diff) {
	struct pm s = { 0 };
	unsigned seeds = diff ? PM_DIFF_SEEDS : PM_SEEDS;
	s.diff = diff;
	s.seed = i % seeds; i /= seeds;
	s.start = i % PM_STARTS; i /= PM_STARTS;
	s.exclusive = i % 2; i /= 2;
	s.dev = i % PM_DEVS;
	return s;
}
static void pm_describe(const struct pm *s, char *buf, size_t len) {
	snprintf(buf, len, "%s, %s, from %s, sequence %u", pm_dev_name[s->dev], s->exclusive ? "exclusive" : "shared",
			 pm_start_name[s->start], s->seed);
}
static void pm_matrix_describe(unsigned i, char *buf, size_t len) {
	struct pm s = pm_scenario(i, false);
	pm_describe(&s, buf, len);
}
static void pm_diff_describe(unsigned i, char *buf, size_t len) {
	struct pm s = pm_scenario(i, true);
	pm_describe(&s, buf, len);
}

static uint32_t pm_seed;
static unsigned rnd(unsigned n) {          // xorshift32: the same sequence for every build
	pm_seed ^= pm_seed << 13;
	pm_seed ^= pm_seed >> 17;
	pm_seed ^= pm_seed << 5;
	return pm_seed % n;
}
static unsigned pm_pick(void) {
	unsigned total = 0, r, op;
	for (op = 0; op < PM_NOPS; op++) total += pm_ops[op].weight;
	r = rnd(total);
	for (op = 0; r >= pm_ops[op].weight; op++) r -= pm_ops[op].weight;
	return op;
}

static fdev *pm_device(unsigned k) {
	fdev *d;
	if (k == 0) return add_speakers();
	if (k == 1) return add_melomania();
	d = add_dev("AppleUSBAudioEngine:Test:Steps:1", "Test DAC in steps");
	d->volume = true;
	d->step = 2;
	d->db = -20;
	default_out = d->id;
	return d;
}

// the Mac's keys count as the user's once the engine's own last change has settled (as in 0.5.5)
static void pm_settled(void) {
	while (fake_clock_ns(CLOCK_UPTIME_RAW) < atomic_load(&vrec.settle_until)) run_ms(10);
}

// at rest: what is heard is LMS's level, at full scale in the samples when that is LMS's volume and
// playing; the device muted when LMS is at 0 and playing, never while its volume stands
static void pm_rest(void) {
	run_ms(5000);
	check_heard("at rest");
	if (lms.volume > 0) {
		// the user's mute, which LMS's mute flag holds while its volume stands (a mute cut short)
		PCHECK(!dev->mute || (dev->user_muted && lms.mute), "at rest, LMS at %g: the device is muted (%s)", lms.volume, trail);
	} else if (!lms_level() && lms.mode == LMS_PLAYING) {
		PCHECK(dev->mute_ctl ? dev->mute != 0 : dev->db <= dev->db_min + dev->step, "at rest, playing, LMS at %g: the device is "
			   "not muted, at %.2f dB (%s)", lms.volume, dev->db, trail);
	}
	if (lms.mode == LMS_PLAYING && lms_level() && lms_level() == lms_gain_of(fabs(lms.volume))) {
		PCHECK(output.gainL == FIXED_ONE && output.gainR == FIXED_ONE, "at rest at LMS's volume, the samples at %u/%u (%s)",
			   output.gainL, output.gainR, trail);
	}
}

static void pm_op(unsigned op) {
	float db;
	switch (op) {
	case PM_PAUSE: lms_pauses(); break;
	case PM_RESUME: lms_resumes(); break;
	case PM_STOP: lms_stops(); break;
	case PM_PLAY:
		if (lms.volume < 0 || lms.mute) lms_moved(); // _Stream's volume(abs): a mute undone, or left set
		lms_play();
		break;
	case PM_NEXT: lms_next_track(); break;
	case PM_VOLUME: {
		double v = rnd(10) ? 1 + rnd(100) : 0;
		said("to %g", v);
		lms_volume(v);
		break;
	}
	case PM_MUTE: lms_muting(true); break;
	case PM_UNMUTE: lms_muting(false); break;
	case PM_MAC_LEVEL:
		db = quantise(dev, dev->db_min + rnd((unsigned)(-dev->db_min * 10)) / 10.0f);
		if (fabsf(db - dev->db) < 1.5f && !dev->mute) break;
		pm_settled();
		said("to %.1f dB", db);
		mac_level(db);
		break;
	case PM_MAC_MUTE:
	case PM_MAC_UNMUTE:
		if (!dev->mute_ctl || (dev->mute != 0) == (op == PM_MAC_MUTE)) break;
		// LMS's mute left set by a play or a resume: LMS takes the Mac's mute (`mixer muting 1`) as
		// done, and the device stays muted by the user, LMS playing; as in 0.5.5, and not this change's
		if (op == PM_MAC_MUTE && lms.mute) break;
		pm_settled();
		mac_mute(op == PM_MAC_MUTE);
		break;
	case PM_SLEEP: {
		unsigned ms = 2000 + rnd(4000);
		said("%u ms", ms);
		lms_sleeps(ms);
		break;
	}
	case PM_CONNECT: lms_connects(); break;
	case PM_GROUP_MUTE:
		if (lms.mode != LMS_PLAYING) break;
		lms_moved();
		lms_fade(-312.5, lms_muted);
		break;
	}
}

static void pm_run(const struct pm *s) {
	em.on = OLD_ENGINE && s->diff;
	em.idle = true;
	pm_seed = 2463534242u ^ (s->seed * 2654435761u) ^ (s->dev << 20) ^ (s->start << 12) ^ (s->exclusive << 4);
	lms_player(pm_device(s->dev), s->exclusive ? "0:1" : "0:0", 40);
	lms_connects();
	run_ms(100);
	lms_play();
	run_ms(1000);
	said("from %s", pm_start_name[s->start]);
	if (s->start == 1) lms_pauses();
	if (s->start == 2) lms_stops();
	if (s->start == 3) lms_muting(true);
	run_ms(1000);
	bool on_a_step = false;                // a pause or a stop came in another fade (a group's mute): it can have
	                                       // put back that fade's last step, until LMS's level comes again
	for (unsigned k = 0; k < PM_LEN && !failed; k++) {
		unsigned op = pm_pick(), writes = dev->vol_writes, r;
		uint64_t at = vt;
		float db = dev->db;
		// LMS's volume stands: unmuted, not changed for a while, no fade under way, the device not
		// muted by the user (LMS's next level above 0 unmutes it, as each level did before)
		bool watch = !s->diff && lms.volume > 0 && !lms.mute && vt - lms.moved > 1500 && !lms.fading && !dev->mute &&
					 (lms.mode != LMS_PAUSED || lms.told) && !on_a_step;
		if (op == PM_PAUSE || op == PM_STOP || op == PM_SLEEP) on_a_step = on_a_step || lms.fading;
		else if (op == PM_RESUME || op == PM_PLAY || op == PM_NEXT || op == PM_CONNECT) on_a_step = false;
		said("%s", pm_ops[op].name);
		mutes = 0;
		pm_op(op);
		if (op == PM_REST) {
			pm_rest();
		} else if (op == PM_LONG) {
			run_ms(IDLE_MS + 2000 + rnd(3000));
		} else {
			r = rnd(10);
			run_ms(s->diff ? 1000 + rnd(2000) : r < 3 ? rnd(120) : r < 8 ? 150 + rnd(1850) : 2500 + rnd(2500));
		}
		if (!watch || lms.moved >= at || lms.volume <= 0) continue;
		if (op == PM_PAUSE || op == PM_STOP || op == PM_SLEEP) {
			PCHECK(mutes <= (op == PM_SLEEP ? 101u : 0u), "%s: the device muted for %u ms (%s)", pm_ops[op].name, mutes, trail);
			if (!lms.fading && lms.mode != LMS_PLAYING) {
				PCHECK(fabsf(dev->db - db) < 0.01f && !dev->mute, "%s: the device at %.2f dB, mute %u, not back at %.2f dB (%s)",
					   pm_ops[op].name, dev->db, dev->mute, db, trail);
			}
		} else if (op == PM_RESUME || op == PM_PLAY || op == PM_NEXT || op == PM_CONNECT || op == PM_REST || op == PM_LONG) {
			PCHECK(dev->vol_writes == writes && !mutes, "%s: %u write(s) to the device's volume, muted for %u ms, now %.2f dB (%s)",
				   pm_ops[op].name, dev->vol_writes - writes, mutes, dev->db, trail);
		}
	}
	if (lms.mode == LMS_PAUSED) lms_resumes();
	else if (lms.mode == LMS_STOPPED) lms_play();
	said("played");
	pm_rest();
	stop();
}

// n scenarios, each in a child of its own, as many at once as the Mac has cores; a child's stderr
// comes back on a pipe, shown for the first that fail. Returns how many failed.
static unsigned in_children(unsigned n, void (*child)(unsigned), void (*describe_one)(unsigned, char *, size_t)) {
	struct { pid_t pid; int fd; unsigned idx; } slot[16] = { { 0 } };
	long cpus = sysconf(_SC_NPROCESSORS_ONLN);
	unsigned slots = cpus < 2 ? 2 : cpus > 16 ? 16 : (unsigned)cpus, started = 0, done = 0, bad = 0, shown = 0;
	while (done < n) {
		for (unsigned k = 0; k < slots && started < n; k++) {
			int p[2];
			pid_t c;
			if (slot[k].pid) continue;
			if (pipe(p)) break;
			if ((c = fork()) < 0) {
				close(p[0]);
				close(p[1]);
				break;
			}
			if (c == 0) {
				close(p[0]);
				dup2(p[1], STDERR_FILENO);
				alarm(60);
				child(started);
				fflush(stderr);
				_exit(failed);
			}
			close(p[1]);
			slot[k].pid = c;
			slot[k].fd = p[0];
			slot[k].idx = started++;
		}
		int status;
		pid_t c = waitpid(-1, &status, 0);
		if (c <= 0) {
			usleep(100000);
			continue;
		}
		for (unsigned k = 0; k < slots; k++) {
			if (slot[k].pid != c) continue;
			char out[3000], desc[200];
			ssize_t len = read(slot[k].fd, out, sizeof(out) - 1);
			close(slot[k].fd);
			if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
				bad++;
				if (shown++ < 8 || getenv("MATRIX_ALL")) {
					describe_one(slot[k].idx, desc, sizeof(desc));
					fprintf(stderr, "    FAILED scenario %u: %s%s\n%.*s", slot[k].idx, desc,
							WIFSIGNALED(status) ? (WTERMSIG(status) == SIGALRM ? " (hung)" : " (crashed)") : "",
							len > 0 ? (int)len : 0, out);
				}
			}
			slot[k].pid = 0;
			done++;
		}
	}
	return bad;
}

static void pm_matrix_child(unsigned i) {
	struct pm s = pm_scenario(i, false);
	level_takes_ms = i % 3 == 2 ? 8 : 0;   // a third of them on a device as slow as a real one
	pm_run(&s);
}
// `PAUSE_ONE=<n> VERBOSE=1 ./test_output_coreaudio "pause: matrix"` replays one, with all it did
static void pause_matrix(void) {
	unsigned bad;
	if (getenv("PAUSE_ONE")) {
		char desc[200];
		pm_matrix_describe((unsigned)atoi(getenv("PAUSE_ONE")), desc, sizeof(desc));
		fprintf(stderr, "    scenario %s: %s\n", getenv("PAUSE_ONE"), desc);
		pm_matrix_child((unsigned)atoi(getenv("PAUSE_ONE")));
		return;
	}
	bad = in_children(PM_MATRIX_N, pm_matrix_child, pm_matrix_describe);
	fprintf(stderr, "    pause matrix: %u scenarios, %u failed\n", PM_MATRIX_N, bad);
	failed = bad != 0;
}

// the differential: each scenario's device calls and volume reports, to <dir>/<n>.txt
static const char *diff_dir;
static void pm_diff_child(unsigned i) {
	struct pm s = pm_scenario(i, true);
	char path[1024], desc[200];
	FILE *f;
	no_checks = true;
#if OLD_ENGINE
	old_engine_strm = em_strm;
#endif
	pm_run(&s);
	pm_describe(&s, desc, sizeof(desc));
	snprintf(path, sizeof(path), "%s/%03u.txt", diff_dir, i);
	if ((f = fopen(path, "w"))) {
		fprintf(f, "%s\n%s\n\n%s", desc, trail, calls);
		fclose(f);
	}
	failed = !f;
}
static int pause_differential(const char *dir) {
	unsigned bad;
	diff_dir = dir;
	bad = in_children(PM_DIFF_N, pm_diff_child, pm_diff_describe);
	printf("pause differential (%s engine): %u scenarios written to %s, %u not\n", OLD_ENGINE ? "an older" : "this", PM_DIFF_N,
		   dir, bad);
	return bad != 0;
}

// ---------------------------------------------------------------------------------------------
// The scenario matrix
//
// Each scenario plays, through LMS's strm commands as slimproto.c runs them: a last track (or
// none), then the device kept open or let go by the idle timeout, then a play of the next track,
// with the decoder finding it before the monitor looks, during the monitor's wait, or after it
// gave up and opened; with or without an interruption (a stop, a new album, a pause) at one point
// of the play, a rate delay, a gapless follower or a synced start. Every frame the device gets is
// then checked against the invariants below, which say what a listener would notice, not how the
// engine decides it.

enum { C44, C96, C176, D64, D128, NCAT };
static const struct { const char *name; unsigned rate; dsd_format fmt; } cat[NCAT] = {
	{ "44.1k PCM", 44100, PCM }, { "96k PCM", 96000, PCM }, { "176.4k PCM", 176400, PCM },
	{ "DSD64 as DoP", 176400, DOP }, { "DSD128 as DoP", 352800, DOP },
};
enum { GAP_KEPT, GAP_RELEASED, GAP_MOVED }; // the device kept open; let go; let go, and another app set it to 48 kHz
enum { DEC_EARLY, DEC_WAIT, DEC_LATE };
enum { I_NONE, I_STOP, I_ALBUM, I_PAUSE, I_SYNC, I_STOP_ALBUM, I_STOP_IDLE_ALBUM };
enum { AT_A, AT_B, AT_C, AT_D, AT_E };
static const char *at_name[] = { "before the monitor's next look", "during its wait for the decoder", "inside the open",
								 "while it buffers", "once it plays" };
struct scen { int prev, gap, next, dec, intr, at, album, delay, follow, slow; };

static void describe(const struct scen *s, char *buf, size_t len) {
	static const char *dec[] = { "the decoder first", "the decoder during the monitor's wait", "the decoder after the open" };
	char intr[96] = "";
	if (s->intr == I_STOP) snprintf(intr, sizeof(intr), ", a stop %s", at_name[s->at]);
	if (s->intr == I_ALBUM) snprintf(intr, sizeof(intr), ", a new album (%s) %s", cat[s->album].name, at_name[s->at]);
	if (s->intr == I_PAUSE) snprintf(intr, sizeof(intr), ", a pause and resume once it plays");
	if (s->intr == I_STOP_ALBUM || s->intr == I_STOP_IDLE_ALBUM) {
		snprintf(intr, sizeof(intr), ", a stop %s, then%s a new album (%s)", at_name[s->at],
				 s->intr == I_STOP_IDLE_ALBUM ? ", after the idle release," : "", cat[s->album].name);
	}
	snprintf(buf, len, "%s%s%s, %s %s, %s%s%s%s%s", s->prev < 0 ? "fresh" : "after ", s->prev < 0 ? "" : cat[s->prev].name,
			 s->gap == GAP_MOVED ? " (the DAC since set to 48 kHz by another app)" : s->prev < 0 ? "" :
			 s->gap == GAP_KEPT ? " (device kept)" : " (device let go)",
			 s->intr == I_SYNC ? "a synced start of" : "play", cat[s->next].name,
			 s->intr == I_SYNC ? "decoded first" : dec[s->dec], intr, s->follow >= 0 ? ", then gapless " : "",
			 s->follow >= 0 ? cat[s->follow].name : "", s->delay ? ", rate delay 200 ms" : "");
	if (s->slow) strncat(buf, ", a slow stream", len - strlen(buf) - 1);
}

#define MAXSCEN 40000
static unsigned make_scenarios(struct scen *out) {
	unsigned n = 0;
	for (int prev = -1; prev < NCAT; prev++) {
		for (int gap = prev < 0 ? GAP_RELEASED : GAP_KEPT; gap <= GAP_MOVED; gap++) {
			for (int next = 0; next < NCAT; next++) {
				for (int delay = 0; delay <= 200; delay += 200) {
					struct scen b = { prev, gap, next, DEC_EARLY, I_NONE, AT_A, -1, delay, -1, 0 };
					out[n] = b;
					out[n++].intr = I_SYNC;
					for (int slow = 0; slow <= 1; slow++)
					for (int dec = DEC_EARLY; dec <= DEC_LATE; dec++) {
						b.slow = slow;
						if (gap == GAP_KEPT && dec == DEC_WAIT) continue; // no monitor: the decoder is early or late
						b.dec = dec;
						out[n++] = b;
						if (gap == GAP_MOVED) continue;                 // that gap matters for the open's rate only
						int followers[2] = { (next + 1) % NCAT, (next + 3) % NCAT };
						for (int f = 0; f < 2; f++) {
							out[n] = b;
							out[n++].follow = followers[f];
						}
						for (int at = AT_A; at <= AT_E; at++) {
							if (at == AT_B && (gap == GAP_KEPT || dec == DEC_EARLY)) continue; // the monitor waits only for a late decoder
							if (at == AT_C && gap == GAP_KEPT) continue;                     // no open by the monitor
							out[n] = b;
							out[n].intr = I_STOP;
							out[n++].at = at;
							if (at == AT_E) continue;
							int albums[3] = { C44, C176, D64 };
							for (int a = 0; a < 3; a++) { // a stop, then a new album (with or without the idle
								out[n] = b;                // release between) and a gapless track after it
								out[n].intr = I_STOP_ALBUM;
								out[n].at = at;
								out[n].album = albums[a];
								out[n++].follow = (albums[a] + 1) % NCAT;
								out[n] = out[n - 1];
								out[n++].intr = I_STOP_IDLE_ALBUM;
							}
							for (int a = 0; a < 3; a++) {
								out[n] = b;
								out[n].intr = I_ALBUM;
								out[n].at = at;
								out[n++].album = albums[a];
								out[n] = out[n - 1];         // and a gapless track after it, at another rate
								out[n++].follow = (albums[a] + 1) % NCAT;
							}
						}
						out[n] = b;
						out[n].intr = I_PAUSE;
						out[n++].at = AT_E;
						if (n > MAXSCEN - 100) abort();  // the table outgrew MAXSCEN
					}
				}
			}
		}
	}
	return n;
}

static struct scen S;                     // the scenario this child plays
static unsigned t_next, t_lead;           // the next track; the one a gapless follower follows
static bool interrupted;

static unsigned frames_for(int c) { return cat[c].rate / 4; } // 1/4 s

// the decoder finds a track of the catalogue: all of it at once, or, from a slow stream, 25 ms of
// it per IOProc call (decoder_tick); the stream has ended once all of it is written
static bool follow_queued;
static unsigned decode(int c) {
	unsigned t;
	LOCK;
	t = _decoder_starts(cat[c].rate, cat[c].fmt, S.slow ? cat[c].rate / 40 : frames_for(c));
	trk[t].target = frames_for(c);
	UNLOCK;
	decoder_done = !S.slow && !follow_queued;
	return t;
}
static void decoder_tick(void) {
	if (!S.slow || !dec_track || trk[dec_track].flushed) return;
	LOCK;
	if (trk[dec_track].written < trk[dec_track].target) {
		unsigned left = trk[dec_track].target - trk[dec_track].written, chunk = trk[dec_track].rate / 40;
		_decoder_writes(left < chunk ? left : chunk);
	}
	UNLOCK;
	if (trk[dec_track].written >= trk[dec_track].target && !follow_queued) decoder_done = true;
}

// the decoder finds the next track (a follower is streamed once it has been decoded and has
// started, as LMS streams the next track)
static void decode_next(void) {
	follow_queued = S.follow >= 0 && S.intr != I_ALBUM && S.intr != I_STOP_ALBUM && S.intr != I_STOP_IDLE_ALBUM;
	t_lead = t_next = decode(S.next);
}

// the interruption; at AT_C it runs on the monitor's thread, inside the open
static void event(void) {
	interrupted = true;
	if (S.intr == I_STOP || S.intr == I_STOP_ALBUM || S.intr == I_STOP_IDLE_ALBUM) {
		strm_q();
	} else if (S.intr == I_ALBUM) {
		strm_q();
		strm_s(1);
		follow_queued = S.follow >= 0;
		t_lead = decode(S.album);
		start_output();
	} else if (S.intr == I_PAUSE) {
		strm_p();
		for (int i = 0; i < 4; i++) tick();
		strm_u(0);
	}
}

static bool all_played(void) {
	for (unsigned t = 1; t <= ntrk; t++) if (!trk[t].flushed && trk[t].played < trk[t].target) return false;
	return true;
}

// the first failure of each invariant, so one scenario can show several
static char whyc[9][200], why[1100];
static unsigned check_no;
#define FAIL(...) do { if (!whyc[check_no][0]) snprintf(whyc[check_no], sizeof(whyc[0]), __VA_ARGS__); } while (0)

static bool dop_rate(unsigned rate) {
	for (unsigned t = 1; t <= ntrk; t++) if (trk[t].fmt != PCM && trk[t].rate == rate) return true;
	return false;
}
static enum kind silence_of(unsigned t) { return trk[t].fmt == PCM ? K_ZERO : K_DOPSIL; }
static bool is_music(enum kind k) { return k == K_PCM || k == K_DOP; }
// the zeros after the last frame of the old rate, in the call that asks for the rate switch (upstream
// pads there too); not the call before an idle release, which is silence of what played (as upstream's
// _output_frames gives while off; LIVE TEST of 0.2.9 found it zero)
static bool boundary_pad(const struct seg *s) { return s->tail && ticks[s->tick].reopen && !ticks[s->tick].off; }

static unsigned rate_changes_at_play;

static void check_invariants(void) {
	check_no = 1;
	// 1. nothing but music, DSD silence under DoP markers, and zeros; DoP silence only at a rate a
	// DoP track of the scenario plays at (anywhere else the DAC plays it as PCM: a square wave at
	// Nyquist, ~-27 dBFS); music only at its own rate, in its own format
	for (unsigned i = 0; i < nsegs; i++) {
		struct seg *s = &segs[i];
		if (s->kind == K_JUNK) FAIL("%u frames that are neither music nor silence at %u Hz (call %u)", s->frames, s->rate, s->tick);
		if (s->kind == K_DOPSIL && !dop_rate(s->rate)) {
			FAIL("%u frames of DoP silence at %u Hz, a rate no DoP track plays at (call %u)", s->frames, s->rate, s->tick);
		}
		if (is_music(s->kind) && s->rate != trk[s->track].rate) {
			FAIL("track %u (%u Hz) played at %u Hz (call %u)", s->track, trk[s->track].rate, s->rate, s->tick);
		}
		if (is_music(s->kind) && (s->kind == K_DOP) != (trk[s->track].fmt != PCM)) {
			FAIL("track %u played as %s (call %u)", s->track, kind_name[s->kind], s->tick);
		}
	}
	check_no = 2;
	// 2. every track in order, none twice, and all of it unless it was stopped
	for (unsigned t = 1; t <= ntrk; t++) {
		if (trk[t].misorder) FAIL("track %u: %u frames out of order", t, trk[t].misorder);
		if (trk[t].played > trk[t].written) FAIL("track %u: %u frames played of %u written", t, trk[t].played, trk[t].written);
		if (!trk[t].flushed && trk[t].played != trk[t].target) {
			FAIL("track %u (%u Hz %s) not stopped, but %u of its %u frames played", t, trk[t].rate,
				 trk[t].fmt == PCM ? "PCM" : "DoP", trk[t].played, trk[t].target);
		}
	}
	check_no = 3;
	// 3. inside a track, in one run of the device (a pause, an underrun): its own silence, so a
	// DoP track keeps the DAC locked and a PCM track gets zeros
	for (unsigned t = 1; t <= ntrk; t++) {
		for (unsigned i = 0; i < nsegs; i++) {
			if (!(is_music(segs[i].kind) && segs[i].track == t)) continue;
			unsigned j = i + 1, last = i;
			for (unsigned k = j; k < nsegs && segs[k].run == segs[i].run; k++) {
				if (is_music(segs[k].kind) && segs[k].track == t) last = k;
				if (is_music(segs[k].kind) && segs[k].track != t) break;
			}
			for (unsigned k = j; k < last; k++) {
				if (!is_music(segs[k].kind) && segs[k].kind != silence_of(t)) {
					FAIL("%u frames of %s inside track %u (%s) at %u Hz (call %u)", segs[k].frames, kind_name[segs[k].kind], t,
						 trk[t].fmt == PCM ? "PCM" : "DoP", segs[k].rate, segs[k].tick);
				}
			}
			i = last;
		}
	}
	check_no = 4;
	// 4. after a track, in the same run, until another is due: its silence (upstream keeps a DoP
	// DAC locked after a stop; a PCM track is followed by zeros)
	{
		unsigned last = 0, run = 0;
		bool due = false;
		for (unsigned i = 0; i < nsegs; i++) {
			struct seg *s = &segs[i];
			if (s->run != run) {
				run = s->run;
				last = 0;
				due = false;
			}
			if (is_music(s->kind)) {
				last = s->track;
				due = false;
				continue;
			}
			if (ticks[s->tick].pend || ticks[s->tick].started) due = true;
			if (!last || due || boundary_pad(s)) continue;
			if (s->kind != silence_of(last)) {
				FAIL("%u frames of %s after track %u (%s) at %u Hz, nothing else due yet (call %u)", s->frames, kind_name[s->kind],
					 last, trk[last].fmt == PCM ? "PCM" : "DoP", s->rate, s->tick);
			}
		}
	}
	check_no = 5;
	// 5. before a track: once its start is the next frame at the device's rate, or output.c has
	// taken its start (the delay's second half), its silence, so the DAC is in the right mode for
	// the music
	for (unsigned i = 0; i < nsegs; i++) {
		struct seg *s = &segs[i];
		unsigned p = ticks[s->tick].pend;
		if (is_music(s->kind) || boundary_pad(s)) continue;
		if (p && s->kind != silence_of(p)) {
			FAIL("%u frames of %s at %u Hz while track %u (%s) was due at that rate (call %u)", s->frames, kind_name[s->kind],
				 s->rate, p, trk[p].fmt == PCM ? "PCM" : "DoP", s->tick);
		}
		for (unsigned t = 1; t <= ntrk; t++) {
			if (trk[t].started && trk[t].played && s->tick > trk[t].start_tick && s->tick < trk[t].first_tick &&
				s->kind != silence_of(t)) {
				FAIL("%u frames of %s at %u Hz after track %u (%s) started, before its music (call %u)", s->frames,
					 kind_name[s->kind], s->rate, t, trk[t].fmt == PCM ? "PCM" : "DoP", s->tick);
			}
		}
	}
	check_no = 6;
	// 6. the delay ("Silence on a rate change"): never longer than set, from one track's music to the
	// next's; between gapless tracks at two rates in one format, all of it (half before the switch,
	// half after)
	for (unsigned a = 1; a <= ntrk; a++) {
		unsigned b = 0, last_a = 0;
		if (!trk[a].played) continue;
		for (unsigned t = 1; t <= ntrk; t++) {
			if (trk[t].played && trk[t].first_tick > trk[a].first_tick && (!b || trk[t].first_tick < trk[b].first_tick)) b = t;
		}
		if (!b) continue;
		for (unsigned i = 0; i < nsegs; i++) if (is_music(segs[i].kind) && segs[i].track == a) last_a = segs[i].tick;
		// a strm q in between (a stop, a new album) restarts the delay, as output.c's flush does
		for (unsigned f = 0; f < nflush; f++) if (flush_ticks[f] > last_a && flush_ticks[f] <= trk[b].first_tick) last_a = flush_ticks[f];
		double pause = 0;
		for (unsigned k = last_a; k <= trk[b].first_tick && k < nticks; k++) pause += ticks[k].pause_s;
		if (pause > S.delay / 1000.0 + 0.002) {
			FAIL("%.3f s of delay silence between track %u (%u Hz) and track %u (%u Hz), more than the %d ms set", pause, a,
				 trk[a].rate, b, trk[b].rate, S.delay);
		}
		bool gapless = S.follow >= 0 && trk[b].rate == cat[S.follow].rate && trk[b].fmt == cat[S.follow].fmt && b == ntrk;
		if (gapless && S.delay && trk[a].rate != trk[b].rate && trk[a].fmt == trk[b].fmt && fabs(pause - S.delay / 1000.0) > 0.002) {
			FAIL("%.3f s of delay silence between gapless tracks %u (%u Hz) and %u (%u Hz), not the %d ms set", pause, a,
				 trk[a].rate, b, trk[b].rate, S.delay);
		}
	}
	check_no = 7;
	// 7. one rate switch for a play whose decoder found the track before the monitor opened (two
	// when it did not), plus one for a gapless follower at another rate
	if (S.intr == I_NONE || S.intr == I_PAUSE || S.intr == I_SYNC) {
		fdev *d = &devs[0];
		unsigned allowed = (S.intr != I_SYNC && S.dec == DEC_LATE ? 2 : 1) + (S.follow >= 0);
		if (d->rate_changes - rate_changes_at_play > allowed) {
			FAIL("%u rate switches for the play, not at most %u", d->rate_changes - rate_changes_at_play, allowed);
		}
	}
	check_no = 0;
	// 0. the scenario ran as described: its next track was decoded unless something replaced it
	if (!t_next && !interrupted) FAIL("the next track was never decoded: the scenario did not run as described");
	check_no = 8;
	// 8. no wasted switch: a reopen the IOProc asked for goes to the rate of the track it just started,
	// or of one then due or played (a reopen for the output going off closes the device: no new run)
	for (unsigned k = 1; k < nticks && k < MAXTICK; k++) {
		if (!ticks[k - 1].reopen || ticks[k].run == ticks[k - 1].run || ticks[k].after_close) continue;
		// a reopen for the track whose start output.c just took is used, whatever comes after it
		bool used = ticks[k - 1].started && trk[ticks[k - 1].started].rate == ticks[k].rate;
		for (unsigned j = k; j < nticks && j < MAXTICK && ticks[j].run == ticks[k].run && !used; j++) {
			used = ticks[j].pend || ticks[j].started;
		}
		for (unsigned i = 0; i < nsegs && !used; i++) used = segs[i].run == ticks[k].run && is_music(segs[i].kind);
		if (!used) FAIL("the device was switched to %u Hz (call %u), where no track was then due or played", ticks[k].rate, k);
	}
	for (unsigned c = 0; c < 9; c++) {
		if (!whyc[c][0]) continue;
		if (why[0]) strncat(why, "\n        ", sizeof(why) - strlen(why) - 1);
		strncat(why, whyc[c], sizeof(why) - strlen(why) - 1);
	}
}

static void run_scenario(void) {
	fdev *d = add_dac();
	unsigned r[] = { 44100, 48000, 88200, 96000, 176400, 192000, 352800 };
	bool done_e = false;
	for (unsigned i = 0; i < 7; i++) d->rates[i] = r[i];
	d->nrates = 7;
	io_frames = 1024;
	start_rate_delay = S.delay;
	gate_monitor = true;
	start(d->uid, "0:1", IDLE_MS, false, false);
	monitor_settle();                         // parked in its first look, the output off
	if (S.prev >= 0) {
		play_track(cat[S.prev].rate, cat[S.prev].fmt, frames_for(S.prev));
		if (S.gap != GAP_KEPT) idle_release();
		else for (int i = 0; i < 3; i++) tick();
	}
	if (S.gap == GAP_MOVED) d->rate = 48000;  // no track of the catalogue is at 48 kHz
	rate_changes_at_play = d->rate_changes;
	strm_q();
	strm_s(1);
	if (S.intr == I_SYNC) {
		decode_next();                        // autostart 0: decoded while the output waits
		strm_u(gettime_ms() + 200);
	} else {
		if (S.dec == DEC_EARLY) decode_next();
		start_output();
		if (S.intr && S.at == AT_A) event();
		if (!device_open()) {
			if (S.intr && S.at == AT_C) during_next_ioproc_create = event;
			monitor_step();                   // its look: the output is on
			if (!device_open() && S.dec == DEC_WAIT) {
				monitor_step();               // one look of its wait for the decoder
				if (S.intr && S.at == AT_B) event();
				if (!interrupted) decode_next();
			} else if (!device_open() && S.dec == DEC_LATE && S.intr && S.at == AT_B) {
				monitor_step();
				event();
			}
			open_device();
			during_next_ioproc_create = NULL;
			if (S.dec == DEC_WAIT && !t_next && !interrupted) decode_next(); // it opened without waiting
		}
		if (S.dec == DEC_LATE && !interrupted) {
			tick();
			tick();
			decode_next();
		}
		if (S.intr && S.at == AT_D) {
			decoder_tick();
			tick();
			event();
		}
		if ((S.intr == I_STOP_ALBUM || S.intr == I_STOP_IDLE_ALBUM) && S.at != AT_E) { // the user picks another album
			if (!device_open() && output_state_now() != OUTPUT_OFF) open_device();
			tick();
			tick();
			if (S.intr == I_STOP_IDLE_ALBUM) idle_release();
			strm_q();
			strm_s(1);
			follow_queued = S.follow >= 0;
			t_lead = decode(S.album);
			start_output();
		}
	}
	for (int i = 0, quiet = 0; i < 8000 && quiet < 6; i++) {
		if (!device_open()) {
			if (output_state_now() == OUTPUT_OFF) break;
			open_device();
			if (!device_open()) break;
		}
		decoder_tick();
		tick();
		if (S.intr && S.at == AT_E && !done_e && t_next && trk[t_next].played >= 2048) {
			done_e = true;
			event();
		}
		if (follow_queued && t_lead && trk[t_lead].started && trk[t_lead].written >= trk[t_lead].target) {
			follow_queued = false;
			decode(S.follow);
		}
		quiet = all_played() && output_state_now() == OUTPUT_STOPPED ? quiet + 1 : 0;
	}
	idle_release();
	check_invariants();
}

static void dump_segments(void) {
	unsigned tick = UINT_MAX;
	for (unsigned i = 0; i < nsegs; i++) {
		struct seg *s = &segs[i];
		if (s->tick != tick) {
			tick = s->tick;
			fprintf(stderr, "  call %u run %u %u Hz%s%s%s:", s->tick, s->run, s->rate,
					ticks[tick].pend ? " [due]" : "", ticks[tick].started ? " [start]" : "", ticks[tick].reopen ? " [reopen]" : "");
		}
		fprintf(stderr, " %u %s%s%s", s->frames, kind_name[s->kind], is_music(s->kind) ? "" : "", s->tail ? " (unfilled)" : "");
		if (is_music(s->kind)) fprintf(stderr, " #%u", s->track);
		if (i + 1 == nsegs || segs[i + 1].tick != tick) fprintf(stderr, "\n");
	}
}

// MATRIX_SIG=<dir>: every scenario's frames, one file each (per segment: run, rate, kind, the
// track for music, frames, and a hash of every sample in it; then PASS or the failures), so two
// builds can be diffed scenario by scenario (`diff -rq`): a change shows every scenario whose output
// it changed, sample for sample, also those no invariant speaks of, so it cannot quietly change what
// already worked. Synced starts are timed by the clock, so they can slip a call, under the parallel
// run's load and now and then even alone (`THE MATRIX IS FRAME-EXACT BUT ONE`): a difference in one
// is the build's only if MATRIX_ONE reruns of both builds never give the same output. A signature
// that cannot be written fails its scenario, so an empty directory never diffs as "no change".
static void write_sig(unsigned idx) {
	char path[1024];
	int n = snprintf(path, sizeof(path), "%s/%u", getenv("MATRIX_SIG"), idx);
	FILE *f = n > 0 && (size_t)n < sizeof(path) ? fopen(path, "w") : NULL;
	bool ok = f != NULL;
	for (unsigned i = 0; ok && i < nsegs; i++) {
		fprintf(f, "%u %u %s", segs[i].run, segs[i].rate, kind_name[segs[i].kind]);
		if (is_music(segs[i].kind)) fprintf(f, " #%u", segs[i].track);
		fprintf(f, " %u %08x%s%s\n", segs[i].frames, segs[i].hash, segs[i].tail ? " tail" : "",
				ticks[segs[i].tick].off ? " off" : "");
	}
	if (ok) fprintf(f, "%s\n", why[0] ? why : "PASS");
	if (f && (ferror(f) | fclose(f))) ok = false;
	if (!ok) {
		int len = (int)strlen(why);
		snprintf(why + len, sizeof(why) - len, "%ssignature not written: %s: %s", len ? "\n        " : "", path,
				 (size_t)n < sizeof(path) ? strerror(errno) : "path too long");
	}
}

// MATRIX_SIG must name a directory this run can write, before any scenario runs
static bool sig_dir_ok(void) {
	const char *dir = getenv("MATRIX_SIG");
	struct stat st;
	if (!dir || (stat(dir, &st) == 0 && S_ISDIR(st.st_mode) && access(dir, W_OK) == 0)) return true;
	fprintf(stderr, "    MATRIX_SIG=%s is not a directory this run can write\n", dir);
	return false;
}

static void matrix(void) {
	static struct scen all[MAXSCEN];
	unsigned n = make_scenarios(all), bad = 0, shown = 0, done = 0, started = 0, slots;
	const char *one = getenv("MATRIX_ONE"), *find = getenv("MATRIX_FIND");
	char desc[300];
	if (find) {                               // lists the scenarios whose description contains it
		for (unsigned i = 0; i < n; i++) {
			describe(&all[i], desc, sizeof(desc));
			if (strstr(desc, find)) fprintf(stderr, "    %u: %s\n", i, desc);
		}
		return;
	}
	if (!sig_dir_ok()) {
		failed = true;
		return;
	}
	if (one) {
		S = all[atoi(one)];
		describe(&S, desc, sizeof(desc));
		fprintf(stderr, "    scenario %s: %s\n", one, desc);
		run_scenario();
		if (getenv("MATRIX_SIG")) write_sig((unsigned)atoi(one));
		if (getenv("VERBOSE")) dump_segments();
		if (why[0]) fprintf(stderr, "    %s\n", why);
		failed = why[0] != 0;
		return;
	}
	struct { pid_t pid; int fd; unsigned idx; } slot[16] = { 0 };
	long cpus = sysconf(_SC_NPROCESSORS_ONLN);
	slots = cpus < 2 ? 2 : cpus > 16 ? 16 : (unsigned)cpus;
	while (done < n) {
		for (unsigned k = 0; k < slots && started < n; k++) {
			if (slot[k].pid) continue;
			int p[2];
			if (pipe(p)) continue;
			pid_t c = fork();
			if (c < 0) {                      // not started: tried again once a child exits
				close(p[0]);
				close(p[1]);
				break;
			}
			if (c == 0) {
				close(p[0]);
				alarm(20);
				S = all[started];
				run_scenario();
				if (getenv("MATRIX_SIG")) write_sig(started);
				if (why[0]) {
					char line[1600];
					describe(&S, desc, sizeof(desc));
					int len = snprintf(line, sizeof(line), "%u: %s\n        %s\n", started, desc, why);
					write(p[1], line, (size_t)len < sizeof(line) ? (size_t)len : sizeof(line) - 1);
				}
				_exit(why[0] ? 1 : 0);
			}
			close(p[1]);
			slot[k].pid = c;
			slot[k].fd = p[0];
			slot[k].idx = started++;
		}
		int status;
		pid_t c = waitpid(-1, &status, 0);
		if (c <= 0) {                         // no child to wait for (a fork failed with none running)
			usleep(100000);
			continue;
		}
		for (unsigned k = 0; k < slots; k++) {
			if (slot[k].pid != c) continue;
			char line[1600];
			ssize_t len = read(slot[k].fd, line, sizeof(line) - 1);
			close(slot[k].fd);
			bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
			if (!ok) {
				bad++;
				if (shown++ < 12 || getenv("MATRIX_ALL")) {
					if (len > 0) {
						line[len] = 0;
						fprintf(stderr, "    FAILED scenario %s", line);
					} else {
						describe(&all[slot[k].idx], desc, sizeof(desc));
						fprintf(stderr, "    FAILED scenario %u: %s\n        %s\n", slot[k].idx, desc,
								WIFSIGNALED(status) ? (WTERMSIG(status) == SIGALRM ? "hung" : "crashed") : "no reason given");
					}
				}
			}
			slot[k].pid = 0;
			done++;
		}
	}
	fprintf(stderr, "    matrix: %u scenarios, %u failed\n", n, bad);
	failed = bad != 0;
}

// ---------------------------------------------------------------------------------------------

static const struct { const char *name; void (*fn)(void); } tests[] = {
	{ "listener removed at exit while a call is running", listener_removed_at_exit_while_a_call_is_running },
	{ "listener moved to a new device while a call is running", listener_moved_to_a_new_device_while_a_call_is_running },
	{ "refused rate gives exclusive access back", refused_rate_gives_exclusive_access_back },
	{ "busy device plays within 5 s of being let go", busy_device_plays_within_5s_of_being_let_go },
	{ "busy device says why at first, then every 5 minutes", busy_device_says_why_at_first_then_every_5_minutes },
	{ "missing device is looked for every 2 s", missing_device_is_looked_for_every_2s },
	{ "LMS level reaches a device absent at init", lms_level_reaches_a_device_absent_at_init },
	{ "device absent at init is watched once open", device_absent_at_init_is_watched_once_open },
	{ "a newer level wins over one being applied", newer_level_wins_over_one_being_applied },
	{ "reports carry what the engine knows of LMS", reports_carry_lms_state },
	{ "fixed volume leaves the device alone", fixed_volume_leaves_the_device_alone },
	{ "Fixed ignores LMS's level", fixed_ignores_lms_level },
	{ "a held level is put on at the start", held_level_put_on_at_the_start },
	{ "a held level is never moved by LMS", held_level_is_never_moved_by_lms },
	{ "a held level is put on once per device", held_level_once_per_device },
	{ "Fixed without a held level leaves the device alone", fixed_without_a_held_level_leaves_the_device_alone },
	{ "a held level needs Fixed", a_held_level_needs_fixed },
	{ "Fixed ignores device volume", fixed_ignores_device_volume },
	{ "own change with a coarse read-back is not reported", own_change_with_a_coarse_read_back_is_not_reported },
	{ "user change reported once, mute reported", user_change_reported_once_and_mute_reported },
	{ "linear mode reports nothing", linear_mode_reports_nothing },
	{ "a stuck dB reading is read through the scalar", a_stuck_db_reading_is_read_through_the_scalar },
	{ "a working dB reading stays the level", a_working_db_reading_stays_the_level },
	{ "a DAC with no volume control is never read or reported", a_dac_with_no_volume_control_is_never_read_or_reported },
	{ "the engine knows LMS's answer to each report", the_engine_knows_lms_answer_to_each_report },
	{ "LMS's answer to a reported level is not put on", lms_answer_to_a_reported_level_is_not_put_on },
	{ "LMS's answer during a drag is not put on", lms_answer_during_a_drag_is_not_put_on },
	{ "a track or album change puts nothing on", a_track_or_album_change_puts_nothing_on },
	{ "a track change leaves a move LMS never got", a_track_change_leaves_a_move_lms_never_got },
	{ "a resume ends where the Mac left the device", a_resume_ends_where_the_mac_left_the_device },
	{ "every other LMS level is put on", every_other_lms_level_is_put_on },
	{ "a level put on clears the reports", a_level_put_on_clears_the_reports },
	{ "a report never answered is forgotten", a_report_never_answered_is_forgotten },
	{ "a pending level goes through the same rules", a_pending_level_goes_through_the_same_rules },
	{ "an engine start keeps the device where it is", an_engine_start_keeps_the_device_where_it_is },
	{ "an engine start puts on a level LMS changed", an_engine_start_puts_on_a_level_lms_changed },
	{ "an engine start unmutes a muted device", an_engine_start_unmutes_a_muted_device },
	{ "a device back with a new ID starts afresh", a_device_back_with_a_new_id_starts_afresh },
	{ "an unmute alone is not a moved level", an_unmute_alone_is_not_a_moved_level },
	{ "exclusive released when the output goes off", exclusive_released_when_the_output_goes_off },
	{ "device follows the track rate", device_follows_the_track_rate },
	{ "close while the monitor opens leaves nothing running", close_while_the_monitor_opens_leaves_nothing_running },
	{ "close while the monitor starts the device stops it", close_while_the_monitor_starts_the_device_stops_it },
	{ "close does not wait for a monitor between retries", close_does_not_wait_for_a_monitor_between_retries },
	{ "a play from idle switches the rate once", a_play_from_idle_switches_the_rate_once },
	{ "a play waits for the decoder and switches the rate once", a_play_waits_for_the_decoder_and_switches_the_rate_once },
	{ "a play the decoder is slow for opens after 150 ms, as before", a_play_the_decoder_is_slow_for_opens_after_150_ms_as_before },
	{ "a resume does not wait", a_resume_does_not_wait },
	{ "a gapless track at another rate reopens", a_gapless_track_at_another_rate_reopens },
	{ "the rate delay is not stretched on a play from idle", the_rate_delay_is_not_stretched_on_a_play_from_idle },
	{ "the rate delay at a gapless boundary is both halves", the_rate_delay_at_a_gapless_boundary_is_both_halves },
	{ "a play from idle after DoP buffers in PCM silence", a_play_from_idle_after_dop_buffers_in_pcm_silence },
	{ "a stop inside the open after DoP leaves PCM silence", a_stop_inside_the_open_after_dop_leaves_pcm_silence },
	{ "a stop before the open after DoP leaves PCM silence", a_stop_before_the_open_after_dop_leaves_pcm_silence },
	{ "DoP silence at the DoP rate is kept", dop_silence_at_the_dop_rate_is_kept },
	{ "the idle release keeps the silence of what played to the close", the_idle_release_keeps_the_silence_of_what_played_to_the_close },
	{ "what plays is reported once per change", what_plays_is_reported_once_per_change },
	{ "nothing is reported while a kept device waits for a first track",
	  nothing_is_reported_while_a_kept_device_waits_for_a_first_track },
	{ "nothing is reported while a first play from idle buffers", nothing_is_reported_while_a_first_play_from_idle_buffers },
	{ "the idle release is reported", the_idle_release_is_reported },
	{ "a play from idle into DoP buffers in DoP silence", a_play_from_idle_into_dop_buffers_in_dop_silence },
	{ "a play from idle after DoP at its rate buffers in PCM silence", a_play_from_idle_after_dop_at_its_rate_buffers_in_pcm_silence },
	{ "a play from idle into DoP at the last rate buffers in DoP silence", a_play_from_idle_into_dop_at_the_last_rate_buffers_in_dop_silence },
	{ "a synced start waits in the pending track's format", a_synced_start_waits_in_the_pending_tracks_format },
	{ "a slow decoder into DoP buffers in PCM at the last rate", a_slow_decoder_into_dop_buffers_in_pcm_at_the_last_rate },
	{ "the rate delay between DoP tracks is DoP silence", the_rate_delay_between_dop_tracks_is_dop_silence },
	{ "the rate delay is not stretched after a flush while buffering", the_rate_delay_is_not_stretched_after_a_flush_while_buffering },
	{ "a stop during the open leaves no rate delay mark", a_stop_during_the_open_leaves_no_rate_delay_mark },
	{ "a play after a stop while buffering opens at its own rate", a_play_after_a_stop_while_buffering_opens_at_its_own_rate },
	{ "pause: a pause puts the device back", a_pause_puts_the_device_back },
	{ "pause: a pause in exclusive mode puts the device back", a_pause_in_exclusive_mode_puts_the_device_back },
	{ "pause: a resume leaves the device alone", a_resume_leaves_the_device_alone },
	{ "pause: a resume after the idle release starts silent", a_resume_after_the_idle_release_starts_silent },
	{ "pause: a stop or the sleep timer puts the device back", a_stop_or_the_sleep_timer_puts_the_device_back },
	{ "pause: a mute in LMS", a_mute_in_lms },
	{ "pause: a group's mute reaches the device", a_groups_mute_reaches_the_device },
	{ "pause: LMS's volume in a pause is the device's", lms_volume_in_a_pause_is_the_devices },
	{ "pause: a volume in a resume's fade makes no blip", a_volume_in_a_resumes_fade_makes_no_blip },
	{ "pause: a resume's fade past LMS's level dip", a_resumes_fade_past_lms_level_dip },
	{ "pause: a volume then a pause or a stop", a_volume_then_a_pause_or_a_stop },
	{ "pause: a volume then a pause, the device slow", a_volume_then_a_pause_on_a_slow_device },
	{ "pause: the Mac's keys in a pause", the_macs_keys_in_a_pause },
	{ "pause: the Mac's mute, then a resume, unmutes as before", the_macs_mute_then_a_resume_unmutes_as_before },
	{ "pause: an engine start in a pause does not mute", an_engine_start_in_a_pause_does_not_mute },
	{ "pause: an engine start in a pause on another level", an_engine_start_in_a_pause_on_another_level },
	{ "pause: a jump or a synced pause", a_jump_or_a_synced_pause },
	{ "pause: a pause in a resume's fade", a_pause_in_a_resumes_fade },
	{ "pause: LMS's balance is kept", lms_balance_is_kept },
	{ "pause: software volume as before", software_volume_as_before },
	{ "pause: a DAC with no volume control as before", a_dac_with_no_volume_control_as_before },
	{ "pause: -X, a pause puts the device back", linear_volume_a_pause_puts_the_device_back },
	{ "pause: Fixed as before", fixed_as_before },
	{ "pause: LMS fixed at 100% as before", lms_fixed_at_100_as_before },
	{ "pause: matrix", pause_matrix },
	{ "matrix", matrix },
};

// <words>: the tests whose name contains them; -<name>: all but the one of that name
static bool chosen(const char *name, int argc, char **argv) {
	if (argc <= 1) return true;
	if (argv[1][0] == '-') return strcmp(name, argv[1] + 1) != 0;
	return strstr(name, argv[1]) != NULL;
}

int main(int argc, char **argv) {
	unsigned n = sizeof(tests) / sizeof(tests[0]), passed = 0;
	if (getenv("PAUSE_DIFF")) return pause_differential(getenv("PAUSE_DIFF")); // scripts/tests/diff_pause_volume.sh
	for (unsigned i = 0; i < n; i++) {
		if (!chosen(tests[i].name, argc, argv)) continue;
		fflush(stdout);
		pid_t child = fork();
		int fork_errno = errno;
		if (child == 0) {
			alarm(strstr(tests[i].name, "matrix") ? 600 : 20); // a hang fails the test instead of the suite
			tests[i].fn();
			fflush(stderr);
			_exit(failed);
		}
		// a test whose fork failed never ran: it fails. waitpid(-1) found no child and left status 0,
		// which passed it (/code-review 2026-10-15 (8) finding 4; matrix() since CODE-REVIEW 2026-10-11 (5))
		int status = 0;
		bool waited = child > 0 && waitpid(child, &status, 0) == child;
		bool ok = waited && WIFEXITED(status) && WEXITSTATUS(status) == 0;
		if (ok) passed++;
		char reason[160] = "";
		if (child < 0) snprintf(reason, sizeof(reason), " (not run: fork: %s)", strerror(fork_errno));
		else if (!waited) snprintf(reason, sizeof(reason), " (its process was not waited for)");
		else if (WIFSIGNALED(status)) snprintf(reason, sizeof(reason), WTERMSIG(status) == SIGALRM ? " (hung)" : " (crashed)");
		fprintf(stdout, "%s %s%s\n", ok ? "ok    " : "FAILED", tests[i].name, reason);
	}
	unsigned ran = 0;
	for (unsigned i = 0; i < n; i++) ran += chosen(tests[i].name, argc, argv);
	printf("output_coreaudio: %u tests, %u passed, %u failed\n", ran, passed, ran - passed);
	printf("result: %s\n", passed == ran && ran > 0 ? "PASS" : "FAIL");
	return passed == ran && ran > 0 ? 0 : 1;
}
