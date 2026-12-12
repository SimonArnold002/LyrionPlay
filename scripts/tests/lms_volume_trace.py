#!/usr/bin/env python3
# LMS volume trace: what LMS sends a squeezelite for each volume action, and when.
#
# A stand-in player (model squeezelite, so LMS treats it as SqueezePlay.pm does LyrionPlay) connects
# over slimproto, PLAYS NOTHING (no stream, no play count, no history entry), and records every frame
# LMS sends, with its arrival time. A plan of LMS commands (mixer volume, muting, power) runs over
# JSON-RPC; the report lists the audg frames each command caused, groups a level LMS sent twice
# within LMS_TWICE_MS (as the engine's LMS_TWICE_NS does), and checks each against what LMS's source
# says it should be: a SETTING (sent twice) or a FADE STEP / REPEAT (sent once).
#
# Nothing on the Mac's or any real player's volume changes. At the end the stand-in disconnects and
# is forgotten (`client forget`); LMS keeps its small prefs block for the test MAC (no CLI removes it),
# so the MAC is fixed to keep it to one.
#
# --eversolo also runs the Eversolo route's rule (squeezelite eversolo-native-dsd, EversoloVolume +
# Library.EversoloLms) on the live levels: every level LMS sends restarts a 200 ms timer
# (LMS_SETTLE_MS); when it fires, LMS is asked `mixer volume ?` then `mixer muting ?` (two
# JSON-RPC calls, one after the other) and the device would move only if that setting changed. The
# report says when the device would move, and to what; the player's samples are left unscaled.
#
#   python3 scripts/tests/lms_volume_trace.py [--server plex] [--json out.json] [--eversolo]

import argparse, json, math, socket, struct, threading, time, urllib.request

TEST_MAC = "02:4c:50:76:74:01"          # locally administered; one fixed test identity
TEST_NAME = "LyrionPlay volume test"
LMS_TWICE_MS = 5.0
CAPS = ("Model=squeezelite,AccuratePlayPoints=1,HasDigitalOut=1,HasPolarityInversion=1,Balance=1,"
        "Firmware=v0-volume-trace,ModelName=SqueezeLite,MaxSampleRate=192000,pcm,flc,mp3")


def now_ms():
    return time.monotonic_ns() / 1e6


class StandIn:
    def __init__(self, server, mac):
        self.mac = mac
        self.sock = socket.create_connection((server, 3483), timeout=10)
        self.sock.settimeout(0.5)
        self.frames = []          # (t_ms, opcode, info)
        self.lock = threading.Lock()
        self.running = True
        self.on_audg = None       # called with the arrival time of every audg (the Eversolo model)
        self.reader = threading.Thread(target=self._read, daemon=True)

    def send(self, opcode, payload):
        self.sock.sendall(opcode + struct.pack(">I", len(payload)) + payload)

    def helo(self):
        mac = bytes(int(x, 16) for x in self.mac.split(":"))
        body = struct.pack(">BB6s16sHII2s", 12, 0, mac, b"\0" * 16, 0, 0, 0, b"EN") + CAPS.encode()
        self.send(b"HELO", body)
        self.reader.start()

    def stat(self, event, server_ts=0):
        body = struct.pack(">4sBBBIIIIHIIIIHIIH", event, 0, 0, 0, 0, 0, 0, 0, 0,
                           int(time.monotonic() * 1000) & 0xFFFFFFFF, 0, 0, 0, 0, 0, server_ts, 0)
        self.send(b"STAT", body)

    def _read(self):
        buf = b""
        while self.running:
            try:
                data = self.sock.recv(65536)
            except socket.timeout:
                continue
            except OSError:
                break
            if not data:
                break
            t = now_ms()
            buf += data
            while len(buf) >= 2:
                n = struct.unpack(">H", buf[:2])[0]
                if len(buf) < 2 + n:
                    break
                frame, buf = buf[2:2 + n], buf[2 + n:]
                self._frame(t, frame[:4], frame[4:])

    def _frame(self, t, op, p):
        info = None
        if op == b"audg" and len(p) >= 18:
            _, _, adjust, _, gl, gr = struct.unpack(">IIBBII", p[:18])
            info = {"gainL": gl, "gainR": gr, "adjust": adjust}
        elif op == b"strm" and len(p) >= 24:
            cmd = chr(p[0])
            info = {"cmd": cmd}
            if cmd == "t":
                self.stat(b"STMt", struct.unpack(">I", p[14:18])[0])
            elif cmd == "q":
                self.stat(b"STMf")
        elif op == b"aude" and len(p) >= 2:
            info = {"spdif": p[0], "dac": p[1]}
        elif op == b"setd" and len(p) >= 1:
            info = {"id": p[0]}
            if p[0] == 0 and len(p) == 1:   # LMS asks the name: answer as squeezelite -n does
                name = TEST_NAME.encode() + b"\0"
                self.send(b"SETD", bytes([0]) + name)
        with self.lock:
            self.frames.append((t, op.decode("latin-1"), info))
        if op == b"audg" and self.on_audg:
            self.on_audg(t)

    def close(self):
        self.running = False
        try:
            self.sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.sock.close()


def lms(server, mac, cmd):
    req = json.dumps({"id": 1, "method": "slim.request", "params": [mac, cmd]}).encode()
    r = urllib.request.Request(f"http://{server}:9000/jsonrpc.js", data=req,
                               headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(r, timeout=10) as f:
        return json.load(f).get("result", {})


class EversoloModel:
    """EversoloVolume's LMS side: sync LMS_SETTLE_MS after LMS's last level, reading its setting."""
    SETTLE_MS = 200

    def __init__(self, server, mac):
        self.server, self.mac = server, mac
        self.timer = None
        self.lock = threading.Lock()
        self.events = []   # dicts: fired, answered, volume, muted, moved, error
        self.at = None     # the (volume, muted) the device was last left at

    def level(self, t):
        with self.lock:              # Handler.removeCallbacks + postDelayed: each level restarts it
            if self.timer:
                self.timer.cancel()
            self.timer = threading.Timer(self.SETTLE_MS / 1000, self._sync)
            self.timer.daemon = True
            self.timer.start()

    def _sync(self):
        fired = now_ms()
        try:
            v = lms(self.server, self.mac, ["mixer", "volume", "?"]).get("_volume")
            m = lms(self.server, self.mac, ["mixer", "muting", "?"]).get("_muting")
            cur = (abs(float(v)), str(m) == "1")
        except Exception as e:
            self.events.append({"fired": fired, "answered": now_ms(), "error": str(e)})
            return
        moved = cur != self.at
        self.at = cur
        self.events.append({"fired": fired, "answered": now_ms(), "volume": cur[0], "muted": cur[1],
                            "moved": moved})


def eversolo_summary(events):
    """The model's summary; LMS's answer times only when it answered a sync, so a run with none (no
    level sent, or every sync unanswered) still writes --json (/code-review 2026-12-12 (3), finding 3)."""
    took = sorted(x["answered"] - x["fired"] for x in events if "error" not in x)
    moves = [x for x in events if x.get("moved")]
    line = (f"Eversolo model: {len(events)} syncs, {len(moves)} device moves, "
            f"{sum(1 for x in events if 'error' in x)} unanswered")
    if took:
        line += (f"; LMS's two answers took min {took[0]:.1f} ms, median {took[len(took) // 2]:.1f} ms, "
                 f"max {took[-1]:.1f} ms")
    return line


def db(gain):
    return "-inf" if gain == 0 else f"{20 * math.log10(gain / 65536):.2f}"


# Each step: a label, the commands, how long to record, and what LMS's 9.2 source says it sends:
#   "setting" = a level sent TWICE (Client::volume saves the pref, whose change hook, Player.pm:75,
#   sends it first; then the request's own send); "once" = a level sent once (a fade step, a
#   temporary level, a repeat of an unchanged value, the connect's re-send).
PLAN = [
    ("set 50 (start)",            [["mixer", "volume", "50"]], 1.0, None),
    ("set 40",                    [["mixer", "volume", "40"]], 1.0, ["setting"]),
    ("set 40 again (unchanged)",  [["mixer", "volume", "40"]], 1.0, ["once"]),
    ("relative +5",               [["mixer", "volume", "+5"]], 1.0, ["setting"]),
    ("relative -10",              [["mixer", "volume", "-10"]], 1.0, ["setting"]),
    ("mute (fade, then 0)",       [["mixer", "muting", "1"]], 1.2, ["once*", "setting"]),
    ("unmute (fade up, then 35)", [["mixer", "muting", "0"]], 1.2, ["once*", "setting"]),
    ("mute, then a volume 0.1 s into its fade", [["mixer", "muting", "1"], 0.1, ["mixer", "volume", "45"]], 1.5, None),
    ("volume while muted",        [["mixer", "muting", "1"], 1.0, ["mixer", "volume", "30"]], 2.0, None),
    ("power off",                 [["power", "0"]], 1.5, None),
    ("set 20 while off",          [["mixer", "volume", "20"]], 1.0, ["setting"]),
    ("power on",                  [["power", "1"]], 1.5, None),
    ("drag 60 down to 33 in 10 moves (as a Material drag)",
     [["mixer", "volume", "60"], 1.0] + [x for v in range(57, 30, -3) for x in (["mixer", "volume", str(v)], 0.03)],
     1.0, None),
    ("slow moves 33, 38, 43, 0.3 s apart", [["mixer", "volume", "38"], 0.3, ["mixer", "volume", "43"]], 1.0, None),
] + [(f"gap sample {i + 1}", [["mixer", "volume", "60" if i % 2 == 0 else "25"]], 0.6, ["setting"])
     for i in range(20)]


def group(audgs):
    """Consecutive identical levels within LMS_TWICE_MS of the first = one level sent more than once.
    A mute or unmute ends with THREE: the fade's last (temporary) step, then the setting twice
    (Player::mute -> Client::volume -> the pref's change hook, then its own send), in one burst."""
    out, i = [], 0
    while i < len(audgs):
        t, a = audgs[i]
        key = (a["gainL"], a["gainR"], a["adjust"])
        j = i + 1
        while j < len(audgs) and (audgs[j][1]["gainL"], audgs[j][1]["gainR"], audgs[j][1]["adjust"]) == key \
                and audgs[j][0] - t < LMS_TWICE_MS:
            j += 1
        copies = j - i
        x = {"t": t, "a": a, "twice": copies >= 2, "copies": copies}
        if copies >= 2:
            x["gap_ms"] = audgs[j - 1][0] - t
        out.append(x)
        i = j
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--server", default="plex")
    ap.add_argument("--mac", default=TEST_MAC)
    ap.add_argument("--json")
    ap.add_argument("--eversolo", action="store_true")
    args = ap.parse_args()

    p = StandIn(args.server, args.mac)
    ev = EversoloModel(args.server, args.mac) if args.eversolo else None
    if ev:
        p.on_audg = ev.level
    t0 = now_ms()
    p.helo()
    time.sleep(2.0)
    connect_end = now_ms()
    steps = [("connect", t0, connect_end, None)]
    try:
        for label, cmds, hold, expect in PLAN:
            start = now_ms()
            for c in cmds:
                if isinstance(c, float):
                    time.sleep(c)
                else:
                    lms(args.server, args.mac, c)
            time.sleep(hold)
            steps.append((label, start, now_ms(), expect))
    finally:
        p.close()
        time.sleep(1.5)
        try:
            lms(args.server, args.mac, ["client", "forget"])
        except Exception as e:
            print(f"client forget failed: {e}")

    with p.lock:
        frames = list(p.frames)

    report, gaps, fails = [], [], 0
    for label, s, e, expect in steps:
        audgs = [(t, i) for t, op, i in frames if op == "audg" and s <= t < e]
        others = [f"{op}{'/' + i['cmd'] if op == 'strm' and i else ''}" for t, op, i in frames
                  if op != "audg" and s <= t < e]
        g = group(audgs)
        kinds = ["setting" if x["twice"] else "once" for x in g]
        for x in g:
            if x["twice"]:
                gaps.append(x["gap_ms"])
        verdict = ""
        if expect is not None:
            ok = (kinds == expect) if "once*" not in expect else (
                len(kinds) >= 2 and kinds[-1] == "setting" and all(k == "once" for k in kinds[:-1]))
            verdict = "AS THE SOURCE SAYS" if ok else "DIFFERS FROM THE SOURCE"
            fails += 0 if ok else 1
        print(f"\n== {label}  {verdict}")
        if others:
            print("   other frames: " + " ".join(others))
        if ev:
            for x in [x for x in ev.events if s <= x["fired"] < e]:
                if "error" in x:
                    print(f"   EVERSOLO  +{x['fired'] - s:8.1f} ms  LMS not read: {x['error']}")
                    continue
                what = (f"device MOVES to {'muted' if x['muted'] else x['volume']}" if x["moved"]
                        else "in step, device left alone")
                print(f"   EVERSOLO  +{x['answered'] - s:8.1f} ms  {what} (asked at +{x['fired'] - s:.1f}, "
                      f"two answers took {x['answered'] - x['fired']:.1f} ms)")
        for x in g:
            a = x["a"]
            lr = db(a["gainL"]) if a["gainL"] == a["gainR"] else f"L {db(a['gainL'])} R {db(a['gainR'])}"
            extra = (f"  x{x['copies']}, {x['gap_ms']:.3f} ms first to last" if x["twice"] else "  once")
            print(f"   +{x['t'] - s:8.1f} ms  {lr:>8} dB  adjust={a['adjust']}{extra}")
        report.append({"step": label, "expect": expect, "kinds": kinds, "verdict": verdict,
                       "levels": [{"t_ms": round(x["t"] - s, 3), "gainL": x["a"]["gainL"],
                                   "gainR": x["a"]["gainR"], "adjust": x["a"]["adjust"],
                                   "twice": x["twice"], "gap_ms": x.get("gap_ms")} for x in g]})

    if gaps:
        gaps.sort()
        print(f"\nlevels sent twice: {len(gaps)}; gap between the copies: min {gaps[0]:.3f} ms, "
              f"median {gaps[len(gaps) // 2]:.3f} ms, max {gaps[-1]:.3f} ms")
    print(f"steps that differ from the source: {fails}")
    if ev:
        print(eversolo_summary(ev.events))
    if args.json:
        with open(args.json, "w") as f:
            json.dump({"steps": report, "gaps_ms": gaps, "eversolo": ev.events if ev else None}, f, indent=1)
    return 1 if fails else 0


if __name__ == "__main__":
    raise SystemExit(main())
