#!/usr/bin/env python3
"""Integration test: calendar.events from the desktop agent -> riserbotd -> UI socket.

Usage: test_calendar.py <path to riserbotd>
Flow:
    1 nothing received yet -> no calendar.events in the snapshot, both sources disconnected
    2 a two-frame batch (status in between) -> nothing until last:true, then config.changed + the merged list
    3 seq gap, a batch cut off by a disconnect, invalid frames -> bad_args, the previous list stays
    4 100 events with the longest titles -> all of them reach the UI in one message
    5 config.reset keeps the connected flags; a restart serves the cached list; an empty batch clears it
"""
import base64, json, os, socket, struct, subprocess, sys, tempfile, time

exe = sys.argv[1]
tmp = tempfile.mkdtemp()
sock_path, cfg_path, log_path = (os.path.join(tmp, n) for n in ("frontend.sock", "config.json", "riserbotd.log"))
TOKEN = "dev-token-1234"


def free_port():
    with socket.socket() as t:
        t.bind(("127.0.0.1", 0))
        return t.getsockname()[1]


port = free_port()
env = dict(os.environ, RISERBOT_AGENT_URL="http://127.0.0.1:%d" % port, RISERBOT_WEATHER_URL="http://127.0.0.1:1", RISERBOT_AIR_URL="",
           RISERBOT_SOCK=sock_path, RISERBOT_CONFIG=cfg_path)
with open(cfg_path, "w") as f:
    json.dump({"agent.token": TOKEN}, f)


def start():
    with open(log_path, "ab") as log:
        return subprocess.Popen([exe], env=env, stdout=log, stderr=log)


class Ui:
    def __init__(self):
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

    def next(self, timeout=5):
        """Next calendar.events / config.changed / config.snapshot, or None after `timeout` seconds."""
        end = time.time() + timeout
        while time.time() < end:
            try:
                m = self.recv(max(0.05, end - time.time()))
            except socket.timeout:
                break
            if m["type"] in ("calendar.events", "config.changed", "config.snapshot"):
                return m
        return None

    def events(self):
        while True:
            m = self.next()
            assert m is not None, "no calendar.events"
            if m["type"] == "calendar.events":
                return m["events"]


class Agent:
    def __init__(self, auth=True):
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
        assert len(p) <= 4096, len(p)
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


def ev(title, start, source="google", allDay=False, **kw):
    return dict({"title": title, "startMs": start, "endMs": start + 1800000, "source": source, "allDay": allDay}, **kw)


def frame(events, seq=0, last=True, sources=("google", "outlook"), **kw):
    return dict({"type": "calendar.events", "seq": seq, "last": last, "sources": list(sources), "events": events}, **kw)


STATUS = {"type": "status", "cpu": 1, "gpu": 1, "ramUsedGB": 1, "ramTotalGB": 2, "diskUsedGB": 1,
          "diskTotalGB": 2, "down": 0, "up": 0, "cpuTemp": None, "gpuTemp": None}
T0 = 1797386400000

proc = start()
try:
    ui = Ui()
    assert "calendar.events" not in [m["type"] for m in ui.snapshot]
    values = ui.snapshot[1]["values"]
    assert values["calendar.google"] is False and values["calendar.outlook"] is False and values["calendar.caldav"] is False, values

    Agent(auth=False).refused(frame([]), "not_ready")

    a = Agent()
    weekly = ev("週會 🎮 \"Q4\"", T0)
    dentist = ev("牙醫", T0 + 86400000, "outlook")
    a.send(frame([weekly], seq=0, last=False))
    a.send(STATUS)
    assert ui.next(timeout=1) is None, "half a batch must not reach the UI"
    a.send(frame([dentist], seq=1))
    assert ui.next() == {"type": "config.changed", "values": {"calendar.google": True, "calendar.outlook": True, "calendar.caldav": False}}
    assert ui.events() == [weekly, dentist]
    good = [weekly, dentist]

    # seq gap
    a.send(frame([ev("a", T0)], seq=0, last=False))
    a.refused(frame([ev("b", T0)], seq=2))
    a.refused(frame([ev("c", T0)], seq=1))  # the batch is gone, it cannot be resumed
    # sources change in the middle of a batch
    a.send(frame([ev("a", T0)], seq=0, last=False))
    a.refused(frame([ev("b", T0)], seq=1, sources=["google"]))

    no_title = ev("x", T0); del no_title["title"]
    bad = [
        frame([], extra=1),
        {"type": "calendar.events", "seq": 0, "last": True, "events": []},
        frame([], sources=["icloud"]),
        frame([no_title]),
        frame([ev("x", T0, extra=1)]),
        frame([ev("x", T0, endMs=T0 - 1)]),
        frame([ev("x", T0, startMs="soon")]),
        frame([ev("x", T0, allDay=1)]),
        frame([ev("x", T0, "outlook")], sources=["google"]),
        frame([ev("x", T0, "caldav")], sources=["google", "outlook"]),   # caldav not listed in sources
        frame([ev("x", T0, "notion")], sources=["google"]),
        frame([], sources=["caldav", "caldav"]),
        frame([ev("", T0)]),
        frame([ev("字" * 81, T0)]),
        frame([ev("🎮" * 41, T0)]),                   # 82 UTF-16 code units
        frame([ev("tab\there", T0)]),
        json.dumps(frame([ev("週會", T0)])),          # \uXXXX escapes, what .NET sends by default
        json.dumps(frame([ev("Steam 🎮", T0)])),
    ]
    for b in bad:
        a.refused(b)
    for i in range(10):                               # 101 events
        a.send(frame([ev("e", T0) for _ in range(10)], seq=i, last=False))
    a.refused(frame([ev("e", T0)], seq=10))
    assert ui.next(timeout=1) is None, "nothing above may change what the UI shows"
    assert Ui().snapshot and True
    ui = Ui()
    assert [m for m in ui.snapshot if m["type"] == "calendar.events"] == [{"type": "calendar.events", "events": good}]

    # a batch cut off by a disconnect cannot be finished by the next connection
    a.send(frame([ev("half", T0)], seq=0, last=False))
    time.sleep(0.3)
    a.s.shutdown(socket.SHUT_RDWR); a.f.close(); a.s.close()
    time.sleep(0.5)
    a = Agent()
    a.refused(frame([ev("tail", T0)], seq=1))

    # the largest list: 100 events, 80 three-byte characters each, sent latest first
    big = [ev("字" * 78 + "%02d" % i, T0 + (99 - i) * 60000) for i in range(100)]
    chunks = [big[i:i + 10] for i in range(0, 100, 10)]
    for i, c in enumerate(chunks):
        a.send(frame(c, seq=i, last=i == len(chunks) - 1))
    assert ui.events() == big[::-1], "all 100, sorted by startMs"

    a.send(frame([weekly], sources=["google"]))
    assert ui.next() == {"type": "config.changed", "values": {"calendar.google": True, "calendar.outlook": False, "calendar.caldav": False}}
    assert ui.events() == [weekly]

    ui.send({"type": "config.reset"})
    m = ui.next()
    assert m["type"] == "config.snapshot" and m["values"]["calendar.google"] is True and m["values"]["calendar.outlook"] is False, m

    proc.terminate(); proc.wait(5)
    proc = start()
    ui = Ui()
    assert [m for m in ui.snapshot if m["type"] == "calendar.events"] == [{"type": "calendar.events", "events": [weekly]}]

    a = Agent()
    a.send(frame([], sources=[]))
    assert ui.next() == {"type": "config.changed", "values": {"calendar.google": False, "calendar.outlook": False, "calendar.caldav": False}}
    assert ui.events() == []

    # caldav: alone, then mixed with the other two, interleaved by startMs
    a.send(frame([ev("nc", T0, "caldav")], sources=["caldav"]))
    assert ui.next() == {"type": "config.changed", "values": {"calendar.google": False, "calendar.outlook": False, "calendar.caldav": True}}
    assert ui.events() == [ev("nc", T0, "caldav")]
    g, o, c = ev("g", T0 + 1, "google"), ev("o", T0 + 2, "outlook"), ev("c", T0 + 3, "caldav")
    a.send(frame([c, g, o], sources=["google", "outlook", "caldav"]))
    assert ui.next() == {"type": "config.changed", "values": {"calendar.google": True, "calendar.outlook": True, "calendar.caldav": True}}
    assert ui.events() == [g, o, c]
    a.send(frame([], sources=[]))
    assert ui.next() == {"type": "config.changed", "values": {"calendar.google": False, "calendar.outlook": False, "calendar.caldav": False}}
    assert ui.events() == []

    for secret in ("週會", "牙醫"):
        assert secret not in open(log_path, encoding="utf-8", errors="replace").read(), "event title leaked into the log"
    print("calendar ok")
finally:
    proc.terminate()
    proc.wait(5)
