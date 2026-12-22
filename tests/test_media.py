#!/usr/bin/env python3
"""Integration test: media.now / media.art from the desktop agent -> riserbotd -> media.state on the UI socket,
and media.control from the UI -> the desktop agent.

Usage: test_media.py <path to riserbotd>
Every case starts its own riserbotd, so a state cached by one case cannot leak into the next.
    1 nothing received yet -> no media.state in the snapshot
    2 media.now (text only) -> media.state; progress counts on in riserbotd (a later UI sees a larger positionMs)
    3 cover: media.now with artId, then media.art in several frames -> media.state with art (and a fresh UI sees it)
    4 a new artId drops the old cover at once (never the previous song's art); the same artId keeps it
    5 active:false clears everything, including the cover
    6 rejected frames (bad fields, bad strings, position > duration, seq gap, wrong artId, not base64, not a JPEG) -> bad_args, state kept
    7 agent disconnect -> stale:true and the position stops; the next media.now clears it
    8 media.control from the UI -> the same message at the agent; bad actions -> bad_args; no agent -> dropped
    9 titles never reach the log, not even in rejected frames
"""
import base64, json, os, socket, struct, subprocess, sys, tempfile, time

exe = sys.argv[1]
TOKEN = "dev-token-1234"
SECRETS = ("機密曲名", "秘密歌手", "Secret album")


def free_port():
    with socket.socket() as t:
        t.bind(("127.0.0.1", 0))
        return t.getsockname()[1]


class Server:
    def __init__(self):
        self.tmp = tempfile.mkdtemp()
        self.sock_path = os.path.join(self.tmp, "frontend.sock")
        self.cfg_path = os.path.join(self.tmp, "config.json")
        self.log_path = os.path.join(self.tmp, "riserbotd.log")
        self.port = free_port()
        self.env = dict(os.environ, RISERBOT_AGENT_URL="http://127.0.0.1:%d" % self.port, RISERBOT_WEATHER_URL="http://127.0.0.1:1",
                        RISERBOT_AIR_URL="", RISERBOT_SOCK=self.sock_path, RISERBOT_CONFIG=self.cfg_path)
        with open(self.cfg_path, "w") as f:
            json.dump({"agent.token": TOKEN}, f)
        self.proc = None

    def start(self):
        with open(self.log_path, "ab") as log:
            self.proc = subprocess.Popen([exe], env=self.env, stdout=log, stderr=log)
        for _ in range(50):  # wait until the agent port accepts connections
            try:
                socket.create_connection(("127.0.0.1", self.port), timeout=1).close()
                return
            except OSError:
                time.sleep(0.1)
        raise SystemExit("riserbotd did not start listening")

    def stop(self):
        if self.proc:
            self.proc.terminate()
            self.proc.wait(5)
            self.proc = None

    def ui(self):
        return Ui(self.sock_path)

    def fresh(self):
        """media.state in the snapshot of a new UI connection. The UI link takes one client at a time, so this
        replaces srv.u: every case reads and sends through srv.u."""
        self.u = self.ui()
        return self.u.snapshot_of("media.state")

    def agent(self, auth=True):
        return Agent(self.port, auth)


class Ui:
    def __init__(self, sock_path):
        for _ in range(50):
            try:
                self.s = socket.socket(socket.AF_UNIX)
                self.s.connect(sock_path)
                break
            except OSError:
                self.s.close()
                time.sleep(0.1)
        else:
            raise SystemExit("cannot connect to the UI socket")
        self.buf = b""
        self.send({"type": "hello", "proto": 1, "client": "riserbot-frontend"})
        self.snapshot = []
        while True:
            m = self.recv()
            self.snapshot.append(m)
            if m["type"] == "sync.done":
                break

    def send(self, o):
        self.s.sendall(json.dumps(o).encode() + b"\n")

    def recv(self, timeout=8):
        self.s.settimeout(timeout)
        while b"\n" not in self.buf:
            d = self.s.recv(65536)
            assert d, "UI socket closed"
            self.buf += d
        line, self.buf = self.buf.split(b"\n", 1)
        assert len(line) <= 65536, "line over the UI's 64 KiB limit: %d" % len(line)
        return json.loads(line)

    def until(self, typ, timeout=5):
        """The next message of type `typ`, or None after `timeout` seconds."""
        end = time.time() + timeout
        while time.time() < end:
            try:
                m = self.recv(max(0.05, end - time.time()))
            except socket.timeout:
                break
            if m["type"] == typ:
                return m
        return None

    def snapshot_of(self, typ):
        """The message of type `typ` in a fresh snapshot, or None."""
        found = [m for m in self.snapshot if m["type"] == typ]
        assert len(found) <= 1, found
        return found[0] if found else None


class Agent:
    def __init__(self, port, auth=True):
        self.s = socket.create_connection(("127.0.0.1", port), timeout=8)
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(("GET /ws/agent HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                        "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n" % key).encode())
        self.f = self.s.makefile("rb")
        assert b"101" in self.f.readline()
        while self.f.readline() != b"\r\n":
            pass
        if auth:
            self.send({"type": "hello", "proto": 1, "client": "riserbot-desktop", "token": TOKEN})
            assert self.recv()["type"] == "hello.ack"

    def send(self, o):
        p = (o if isinstance(o, str) else json.dumps(o, ensure_ascii=False, separators=(",", ":"))).encode()
        assert len(p) <= 4096, len(p)  # riserbotd's MAX_FRAME
        m = os.urandom(4)
        h = bytes([0x81, 0x80 | len(p)]) if len(p) < 126 else bytes([0x81, 0xfe]) + struct.pack(">H", len(p))
        self.s.sendall(h + m + bytes(b ^ m[i % 4] for i, b in enumerate(p)))

    def recv(self):  # skips ui.info, which riserbotd pushes whenever a UI comes or goes
        while True:
            b0, n = self.f.read(2)
            n &= 0x7f
            if n == 126:
                n = struct.unpack(">H", self.f.read(2))[0]
            m = json.loads(self.f.read(n))
            if m.get("type") != "ui.info":
                return m

    def refused(self, o, code="bad_args"):
        self.send(o)
        assert self.recv() == {"type": "error", "code": code}, (code, o)

    def close(self):
        self.s.shutdown(socket.SHUT_RDWR)
        self.f.close()
        self.s.close()



def now(**kw):
    o = {"type": "media.now", "active": True, "title": "Song", "playing": True}
    o.update(kw)
    return o


# A tiny JPEG-looking payload: "/9j/" is base64 of FF D8 FF. Frames are multiples of 3 raw bytes, except the last.
RAW = b"\xff\xd8\xff" + bytes(range(256)) * 20
RAW2 = b"\xff\xd8\xff" + bytes(range(255, 0, -1)) * 10


def art_frames(art_id, raw, chunk=2700):
    parts = [raw[i:i + chunk] for i in range(0, len(raw), chunk)]
    return [{"type": "media.art", "artId": art_id, "seq": i, "last": i == len(parts) - 1,
             "data": base64.b64encode(p).decode()} for i, p in enumerate(parts)]


def b64(raw):
    return base64.b64encode(raw).decode()


def case_nothing_received(srv):
    assert srv.ui().snapshot_of("media.state") is None


def case_text_and_progress(srv):
    a = srv.agent()
    srv.u = srv.ui()
    a.send(now(app="Spotify", artist="Kumachan", album="Al", durationMs=200000, positionMs=5000))
    m = srv.u.until("media.state")
    assert m == {"type": "media.state", "active": True, "app": "Spotify", "title": "Song", "artist": "Kumachan", "album": "Al",
                 "playing": True, "durationMs": 200000, "positionMs": m["positionMs"]}, m
    assert 5000 <= m["positionMs"] < 5500
    time.sleep(1.2)
    later = srv.fresh()
    assert 6100 <= later["positionMs"] < 7000, later  # counted on while playing
    a.send(now(playing=False, durationMs=200000, positionMs=10000))
    assert srv.u.until("media.state")["playing"] is False
    time.sleep(0.6)
    assert srv.fresh()["positionMs"] < 10500  # paused: does not advance
    a.send(now(durationMs=1000, positionMs=1000))  # at the end: capped
    srv.u.until("media.state")
    time.sleep(0.5)
    assert srv.fresh()["positionMs"] == 1000
    a.send(now())  # no durationMs, no artist: those keys stay out
    m = srv.u.until("media.state")
    assert m == {"type": "media.state", "active": True, "title": "Song", "playing": True}, m


def case_cover(srv):
    a = srv.agent()
    srv.u = srv.ui()
    a.send(now(artId=5))
    assert "art" not in srv.u.until("media.state")
    frames = art_frames(5, RAW)
    assert len(frames) > 1
    for f in frames[:-1]:
        a.send(f)
    assert srv.u.until("media.state", timeout=1) is None, "half a cover must not reach the UI"
    a.send(frames[-1])
    m = srv.u.until("media.state")
    assert base64.b64decode(m["art"]) == RAW
    assert srv.fresh()["art"] == m["art"]
    a.send(now(artId=5, playing=False))  # same cover: kept
    assert base64.b64decode(srv.u.until("media.state")["art"]) == RAW


def case_new_cover_drops_old(srv):
    a = srv.agent()
    srv.u = srv.ui()
    a.send(now(artId=1))
    srv.u.until("media.state")
    for f in art_frames(1, RAW):
        a.send(f)
    assert "art" in srv.u.until("media.state")
    a.send(now(title="Next", artId=2))
    m = srv.u.until("media.state")
    assert m["title"] == "Next" and "art" not in m, "the previous song's cover must go at once"
    a.send(now(title="Third"))  # no cover at all
    assert "art" not in srv.u.until("media.state")
    a.send(now(title="Fourth", artId=3))
    srv.u.until("media.state")
    for f in art_frames(2, RAW2):  # late cover of an older song
        a.refused(f)
    assert "art" not in srv.fresh()


def case_inactive_clears(srv):
    a = srv.agent()
    srv.u = srv.ui()
    a.send(now(artId=1))
    srv.u.until("media.state")
    for f in art_frames(1, RAW):
        a.send(f)
    srv.u.until("media.state")
    a.send({"type": "media.now", "active": False})
    assert srv.u.until("media.state") == {"type": "media.state", "active": False}
    assert srv.fresh() == {"type": "media.state", "active": False}
    a.refused({"type": "media.now", "active": False, "title": "x"})  # nothing else is allowed with active:false


def case_rejected_keeps_old(srv):
    a = srv.agent()
    srv.u = srv.ui()
    a.send(now(artId=9, durationMs=100000))
    srv.u.until("media.state")
    for f in art_frames(9, RAW):
        a.send(f)
    good = srv.u.until("media.state")
    for bad in [now(title=""), now(title="x" * 101), now(artist="y" * 81), now(playing="yes"), now(extra=1), now(durationMs=0),
                now(durationMs=1000, positionMs=2000), now(positionMs=-1), now(artId="a"), json.dumps(now(title="x")).replace("\"x\"", "\"\\u00e9\""),
                now(title="line\nbreak"), {"type": "media.now", "title": "no active"}, {"type": "media.now", "active": True, "playing": True}]:
        a.refused(bad)
    a.send(now(artId=10))
    srv.u.until("media.state")
    frames = art_frames(10, RAW)
    a.refused(dict(frames[1], seq=2))                 # seq gap (0 never sent)
    a.refused(dict(frames[0], artId=11))              # not the current song
    a.refused(dict(frames[0], data="@@@@"))           # not base64
    a.refused(dict(frames[0], data=b64(b"not a jpeg at all")))  # first frame must be non-last here, so send as a whole below
    a.refused({"type": "media.art", "artId": 10, "seq": 0, "last": True, "data": b64(b"hello world, not a jpeg")})
    a.refused(dict(frames[0], extra=1))
    a.refused(dict(frames[0], data="A" * 3601))
    a.send(dict(frames[0], last=False))
    a.refused(dict(frames[1], seq=2))                 # gap after a good first frame
    a.refused(dict(frames[0], seq=1))                 # a batch that does not start at 0 is not a batch
    a.refused({"type": "media.art", "artId": 10, "seq": 0, "last": False, "data": "QUJD="})  # '=' before the last frame
    st = srv.fresh()
    assert st["title"] == "Song" and "art" not in st, st  # media.now(artId=10) was accepted; its cover never completed


def case_agent_gone_stale(srv):
    a = srv.agent()
    srv.u = srv.ui()
    a.send(now(durationMs=200000, positionMs=5000))
    srv.u.until("media.state")
    time.sleep(0.5)
    a.close()
    m = srv.u.until("media.state")
    assert m["stale"] is True and m["title"] == "Song", m
    p = m["positionMs"]
    time.sleep(0.8)
    again = srv.fresh()
    assert again["stale"] is True and again["positionMs"] == p, "progress must stop while the desktop is away"
    a = srv.agent()
    a.send(now(title="Back", durationMs=200000, positionMs=1000))
    m = srv.u.until("media.state")
    assert m["title"] == "Back" and "stale" not in m


def case_agent_gone_inactive_silent(srv):
    a = srv.agent()
    srv.u = srv.ui()
    a.send({"type": "media.now", "active": False})
    srv.u.until("media.state")
    a.close()
    assert srv.u.until("media.state", timeout=1) is None  # nothing to mark stale


def case_control(srv):
    a = srv.agent()
    srv.u = srv.ui()
    for action in ("previous", "playPause", "next"):
        srv.u.send({"type": "media.control", "action": action})
        assert a.recv() == {"type": "media.control", "action": action}
    for bad in [{"type": "media.control", "action": "stop"}, {"type": "media.control"},
                {"type": "media.control", "action": "next", "extra": 1}, {"type": "media.control", "action": 1}]:
        srv.u.send(bad)
        assert srv.u.until("error") == {"type": "error", "code": "bad_args"}, bad
    a.close()
    time.sleep(0.5)
    srv.u.send({"type": "media.control", "action": "next"})  # no agent: dropped, the UI link stays
    srv.u.send({"type": "media.control", "action": "bad"})
    assert srv.u.until("error") == {"type": "error", "code": "bad_args"}


def case_not_logged(srv):
    a = srv.agent()
    a.send(now(title=SECRETS[0], artist=SECRETS[1], album=SECRETS[2]))
    a.refused(now(title=SECRETS[0], artist=SECRETS[1], playing="no"))
    a.refused(json.dumps(now(title="x")).replace("\"x\"", "\"" + SECRETS[2] + "\\u00e9\""))


CASES = [case_nothing_received, case_text_and_progress, case_cover, case_new_cover_drops_old, case_inactive_clears,
         case_rejected_keeps_old, case_agent_gone_stale, case_agent_gone_inactive_silent, case_control, case_not_logged]

servers = []
for case in CASES:
    srv = Server()
    servers.append(srv)
    srv.start()
    try:
        case(srv)
    finally:
        srv.stop()
    print(case.__name__, "ok")

for srv in servers:
    log = open(srv.log_path, encoding="utf-8", errors="replace").read()
    for secret in SECRETS:
        assert secret not in log, "media text leaked into the log"
print("media ok")
