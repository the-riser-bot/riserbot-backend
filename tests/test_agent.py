#!/usr/bin/env python3
"""Integration test: desktop agent channel (/ws/agent) and REST /api/config of riserbotd.

Usage: test_agent.py <path to riserbotd>
Flow (prints ==> [n/6]):
    1 temp dir, config with agent.token, riserbotd on 127.0.0.1:<free port> (bind failure = test failure)
    2 handshake failures: wrong / unset token, wrong proto, bad hello, oversize frame, 5 s without hello
    3 good flow: status -> UI socket gets pc.connection then pc.stats; bad status keeps the connection;
      ping -> pong; a second authenticated agent replaces the first; a wrong-token one does not
    3b control: levels / launcher.catalog / app.launch.result reach the UI rebuilt; UI commands (power, volume,
      brightness, mic, micMute, macros, app.launch) reach the agent as agent.schema.json messages; bad args -> bad_args
    4 offline: no status for 5 s -> UI gets all-zero pc.stats then pc.connection offline; UI reconnect snapshot
    5 REST /api/config: 401 without token, GET, POST (UI gets config.changed), 400 for agent.token and bad values
Prints "agent ok"; any failed assert exits non-zero.
"""
import re
import base64, json, os, socket, struct, subprocess, sys, tempfile, time, urllib.error, urllib.request

exe = sys.argv[1]
tmp = tempfile.mkdtemp()
sock_path, cfg_path, log_path = (os.path.join(tmp, n) for n in ("frontend.sock", "config.json", "riserbotd.log"))
TOKEN = "dev-token-1234"


def free_port():
    with socket.socket() as t:
        t.bind(("127.0.0.1", 0))
        return t.getsockname()[1]


port = free_port()
env = dict(os.environ, RISERBOT_AGENT_URL="http://127.0.0.1:%d" % port, RISERBOT_WEATHER_URL="http://127.0.0.1:1", RISERBOT_AIR_URL="", RISERBOT_SOCK=sock_path, RISERBOT_CONFIG=cfg_path)


def start(token):
    with open(cfg_path, "w") as f:
        json.dump({"agent.token": token} if token else {}, f)
    with open(log_path, "ab") as log:
        return subprocess.Popen([exe], env=env, stdout=log, stderr=log)


class Ui:  # NDJSON client of the UI socket
    def __init__(self, **hello_extra):
        for _ in range(50):
            try:
                self.s = socket.socket(socket.AF_UNIX)
                self.s.connect(sock_path)
                break
            except OSError:
                self.s.close()
                time.sleep(0.1)
        else:
            raise SystemExit("cannot connect to the UI socket (riserbotd failed to start?)")
        self.s.settimeout(8)
        self.buf = b""
        self.send(dict({"type": "hello", "proto": 1, "client": "riserbot-frontend"}, **hello_extra))
        self.snapshot = []
        while True:
            m = self.recv()
            self.snapshot.append(m)
            if m["type"] == "sync.done":
                break

    def send(self, o):
        self.s.sendall(json.dumps(o).encode() + b"\n")

    def recv(self):
        while b"\n" not in self.buf:
            d = self.s.recv(65536)
            assert d, "UI socket closed"
            self.buf += d
        line, self.buf = self.buf.split(b"\n", 1)
        return json.loads(line)

    def next_pc(self):  # skip unrelated pushes (network.status ...)
        while True:
            m = self.recv()
            if m["type"].startswith("pc.") or m["type"] in ("config.changed", "launcher.catalog", "app.launch.result", "error"):
                return m


class Ws:  # minimal RFC 6455 client (text frames, masked)
    def __init__(self):
        self.s = None
        for _ in range(50):
            try:
                self.s = socket.create_connection(("127.0.0.1", port), timeout=8)
                break
            except OSError:
                time.sleep(0.1)
        else:
            raise SystemExit("cannot connect to the agent port (bind failed?)")
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(("GET /ws/agent HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                        "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n" % key).encode())
        self.buf = b""
        while b"\r\n\r\n" not in self.buf:
            self.buf += self.s.recv(4096)
        head, self.buf = self.buf.split(b"\r\n\r\n", 1)
        assert b"101" in head.split(b"\r\n")[0], head

    def send_raw(self, op, payload):
        mask = os.urandom(4)
        n = len(payload)
        hdr = bytes([0x80 | op]) + (bytes([0x80 | n]) if n < 126 else bytes([0x80 | 126]) + struct.pack(">H", n))
        self.s.sendall(hdr + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(payload)))

    def send(self, o):
        self.send_raw(1, (o if isinstance(o, str) else json.dumps(o, ensure_ascii=False)).encode())  # raw UTF-8 like QJsonDocument; mongoose does not decode \\uXXXX above ASCII

    def frame(self):  # -> (opcode, payload) or None when closed
        def need(n):
            while len(self.buf) < n:
                d = self.s.recv(65536)
                if not d:
                    return False
                self.buf += d
            return True
        if not need(2):
            return None
        op, ln = self.buf[0] & 0x0f, self.buf[1] & 0x7f
        off = 2
        if ln == 126:
            if not need(4):
                return None
            ln, off = struct.unpack(">H", self.buf[2:4])[0], 4
        if not need(off + ln):
            return None
        p, self.buf = self.buf[off:off + ln], self.buf[off + ln:]
        return op, p

    def recv(self, ui_info=False):  # ui.info can arrive at any time: skipped unless the test asks for it
        while True:
            f = self.frame()
            if f is None:
                return None
            if f[0] == 1:
                m = json.loads(f[1])
                if ui_info or m.get("type") != "ui.info":
                    return m
            if f[0] == 8:
                return None


def hello(token=TOKEN, **kw):
    return dict({"type": "hello", "proto": 1, "client": "riserbot-desktop", "token": token}, **kw)


STATUS = {"type": "status", "cpu": 35.5, "gpu": 20, "ramUsedGB": 24.5, "ramTotalGB": 64, "diskUsedGB": 1024,
          "diskTotalGB": 4096, "down": 1.5, "up": 0.3, "cpuTemp": 52, "gpuTemp": None}


INFO = {"type": "info", "name": "DESKTOP-RISER", "cpu": "AMD Ryzen 7 5800X", "gpu": "NVIDIA GeForce RTX 3070",
        "os": "Windows 11 Pro 23H2"}
PC_INFO = dict(INFO, type="pc.info")


def rest(method, path, body=None, token=TOKEN):
    req = urllib.request.Request("http://127.0.0.1:%d%s" % (port, path), method=method,
                                 data=json.dumps(body).encode() if body is not None else None)
    if token:
        req.add_header("Authorization", "Bearer " + token)
    try:
        with urllib.request.urlopen(req, timeout=5) as r:
            return r.status, json.loads(r.read())
    except urllib.error.HTTPError as e:
        return e.code, json.loads(e.read())


proc = None
try:
    print("==> [1/6] Starting riserbotd with agent.token set")
    proc = start(TOKEN)
    ui = Ui()
    assert [m["type"] for m in ui.snapshot] == ["hello.ack", "config.snapshot", "network.status", "pc.connection",
                                                 "pc.macros", "pomodoro.state", "system.update", "sync.done"], ui.snapshot
    assert ui.snapshot[3] == {"type": "pc.connection", "online": False, "waking": False}
    assert ui.snapshot[1]["values"]["agent.tokenSet"] is True and "agent.token" not in ui.snapshot[1]["values"]

    print("==> [2/6] Handshake failures")
    for h, code in ((hello("wrong-token-99"), "auth_failed"), (hello(proto=2), "proto_mismatch"),
                    (hello(client="someone"), "bad_args"), (hello(extra=1), "bad_args"), (hello("short"), "bad_args")):
        w = Ws()
        w.send(h)
        assert w.recv() == {"type": "error", "code": code}, (h, code)
        assert w.recv() is None, "connection should close after " + code
    w = Ws()
    w.send({"type": "status"})
    assert w.recv() == {"type": "error", "code": "not_ready"}
    w.send("{not json")
    assert w.recv()["code"] == "bad_json"
    w.send({"type": "nope"})
    assert w.recv()["code"] == "bad_type"
    w.send_raw(1, b"x" * 5000)
    assert w.recv() == {"type": "error", "code": "too_large"} and w.recv() is None
    w = Ws()  # no hello within 5 s
    t0 = time.time()
    r = w.recv(); dt = time.time() - t0
    assert r is None and 4 < dt < 8, (r, dt)

    print("==> [3/6] Status flow, replacement, ping")
    a = Ws()
    a.send(hello(version="test"))
    ack = a.recv()
    # vX.Y.Z-<commit>[-dirty]; <commit> is git describe --abbrev=7 (7+ characters); "unknown" when built outside a git checkout
    assert re.fullmatch(r"v\d+\.\d+\.\d+-([0-9a-f]{7,}(-dirty)?|unknown)", ack.pop("version", "")), ack
    assert ack == {"type": "hello.ack", "proto": 1}
    a.send(INFO)  # sent right after hello.ack, before the first status: held until the PC is online
    a.send(STATUS)
    assert ui.next_pc() == {"type": "pc.connection", "online": True, "waking": False}
    assert ui.next_pc() == PC_INFO
    m = ui.next_pc()
    assert m["type"] == "pc.stats" and m["cpu"] == 35.5 and m["cpuTemp"] == 52 and m["gpuTemp"] is None, m
    a.send(dict(STATUS, cpu=200))  # invalid: bad_args, connection stays, UI sees nothing
    assert a.recv()["code"] == "bad_args"
    a.send(dict(STATUS, cpu=10))
    assert ui.next_pc()["cpu"] == 10.0
    a.send(dict(STATUS, cpuMHz=3600))  # optional clock is forwarded; absent = null
    assert ui.next_pc()["cpuMHz"] == 3600
    a.send(STATUS)
    assert ui.next_pc()["cpuMHz"] is None
    a.send_raw(9, b"hi")  # ping -> pong
    f = a.frame()
    assert f == (10, b"hi"), f
    bad = Ws()  # wrong token does not disturb the current agent
    bad.send(hello("wrong-token-99"))
    assert bad.recv()["code"] == "auth_failed"
    a.send(dict(STATUS, cpu=11))
    assert ui.next_pc()["cpu"] == 11.0
    b = Ws()  # authenticated newcomer replaces a, UI does not flicker offline
    b.send(hello())
    assert b.recv()["type"] == "hello.ack"
    assert a.recv() is None, "old agent should be closed"
    b.send(INFO)  # already online: forwarded at once
    assert ui.next_pc() == PC_INFO
    b.send(dict(INFO, extra=1))
    assert b.recv() == {"type": "error", "code": "bad_args"}
    b.send(dict(STATUS, cpu=12))
    m = ui.next_pc()
    assert m["type"] == "pc.stats" and m["cpu"] == 12.0, m

    print("==> [5/6] Control: levels, catalog, commands")
    b.send({"type": "levels", "volume": 40, "brightness": 70, "muted": False, "mic": 20, "micMuted": True})
    assert ui.next_pc() == {"type": "pc.levels", "volume": 40, "brightness": 70, "muted": False, "mic": 20, "micMuted": True}
    b.send({"type": "levels", "volume": 140, "brightness": 70, "muted": False, "mic": 20, "micMuted": True})
    assert b.recv() == {"type": "error", "code": "bad_args"}
    b.send({"type": "launcher.catalog", "apps": [{"id": "calc", "name": "\u8a08\u7b97\u6a5f", "icon": "calc"}]})
    assert ui.next_pc() == {"type": "launcher.catalog", "apps": [{"id": "calc", "name": "\u8a08\u7b97\u6a5f", "icon": "calc"}]}
    b.send({"type": "launcher.catalog", "apps": [{"id": "calc", "name": "x", "icon": "calc", "path": "C:\\evil.exe"}]})
    assert b.recv()["code"] == "bad_args"
    for cmd, want in (({"type": "pc.shutdown"}, {"type": "power", "action": "shutdown"}),
                      ({"type": "pc.volume", "value": 35}, {"type": "volume", "value": 35}),
                      ({"type": "pc.brightness", "value": 60}, {"type": "brightness", "value": 60}),
                      ({"type": "pc.mic", "value": 10}, {"type": "mic", "value": 10}),
                      ({"type": "pc.micMute", "muted": False}, {"type": "micMute", "muted": False}),
                      ({"type": "pc.macro", "id": "mute"}, {"type": "keys", "keys": "volumemute"}),
                      ({"type": "pc.macro", "id": "lock"}, {"type": "power", "action": "lock"}),
                      ({"type": "app.launch", "id": "calc"}, {"type": "app.launch", "id": "calc"})):
        ui.send(cmd)
        assert b.recv() == want, (cmd, want)
    for bad in ({"type": "pc.volume", "value": 101}, {"type": "pc.macro", "id": "format-c"}, {"type": "app.launch", "id": "C:\\x"}):
        ui.send(bad)
        assert ui.next_pc() == {"type": "error", "code": "bad_args"}, bad
    ui.send({"type": "pc.wake"})  # power-on is not implemented (planned over PCIe, M3)
    assert ui.next_pc() == {"type": "error", "code": "bad_type"}
    b.send({"type": "app.launch.result", "id": "calc", "ok": False, "error": "not_found"})
    assert ui.next_pc() == {"type": "app.launch.result", "id": "calc", "ok": False, "error": "not_found"}
    b.send(dict(STATUS, cpu=13))  # keep the heartbeat alive for the next stage
    assert ui.next_pc()["cpu"] == 13.0

    print("==> [4/6] Offline after 5 s without status; reconnect snapshot")
    ui2 = Ui()
    assert [m["type"] for m in ui2.snapshot[3:8]] == ["pc.connection", "pc.levels", "pc.macros", "pc.info", "pc.stats"], ui2.snapshot
    assert ui2.snapshot[3]["online"] is True and ui2.snapshot[-3]["type"] == "launcher.catalog", ui2.snapshot
    m = ui2.next_pc()
    assert m["type"] == "pc.stats" and m["cpu"] == 0 and m["cpuTemp"] is None, m
    assert ui2.next_pc() == {"type": "pc.connection", "online": False, "waking": False}
    assert b.recv() is None
    ui3 = Ui()
    assert ui3.snapshot[3] == {"type": "pc.connection", "online": False, "waking": False} and len(ui3.snapshot) == 8

    print("==> [6/6] REST /api/config")
    assert rest("GET", "/api/config", token=None)[0] == 401
    assert rest("GET", "/api/config", token="wrong-token-99")[0] == 401
    code, body = rest("GET", "/api/config")
    assert code == 200 and body["values"]["pomodoro.focus"] == 25 and "agent.token" not in body["values"], body
    code, body = rest("POST", "/api/config", {"values": {"pomodoro.focus": 40, "weather.city": "Taichung"}})
    assert code == 200 and body == {"values": {"pomodoro.focus": 40, "weather.city": "Taichung"}}, body
    m = ui3.next_pc()
    assert m == {"type": "config.changed", "values": {"pomodoro.focus": 40, "weather.city": "Taichung"}}, m
    assert rest("POST", "/api/config", {"values": {"agent.token": "another-token-1"}})[0] == 400
    assert rest("POST", "/api/config", {"values": {"pomodoro.focus": 0}})[0] == 400
    assert rest("POST", "/api/config", {"nope": 1})[0] == 400
    assert rest("PUT", "/api/config", {"values": {}})[0] == 405
    assert rest("GET", "/api/other")[0] == 404

    print("==> [ui.info] UI version forwarded to the desktop agent")
    proc.terminate(); proc.wait(5)
    proc = start(TOKEN)

    def expect_ui(w, version):
        m = w.recv(ui_info=True)
        assert m == {"type": "ui.info", "version": version}, (m, version)

    def agent():
        w = Ws()
        w.send(hello())
        assert w.recv(ui_info=True)["type"] == "hello.ack", "hello.ack must come before ui.info"
        return w

    def drop_ui(u, w):
        u.s.close()
        expect_ui(w, "")

    u = Ui(version="0.4.0")  # 1: UI first, agent second
    w = agent()
    expect_ui(w, "0.4.0")
    drop_ui(u, w)  # 3: UI disconnects
    w.s.close()
    w = agent()  # 2: agent first, UI second
    expect_ui(w, "")
    u = Ui(version="0.4.0")
    expect_ui(w, "0.4.0")
    drop_ui(u, w)
    for extra in ({}, {"version": 5}, {"version": "x" * 33}, {"version": "1.0\n2"}):  # 4: missing or unusable
        u = Ui(**extra)
        assert u.snapshot[-1] == {"type": "sync.done"}
        expect_ui(w, "")
        drop_ui(u, w)
    u = Ui(version='0.5.0+"q"')  # escaped properly
    expect_ui(w, '0.5.0+"q"')
    old = socket.socket(socket.AF_UNIX)  # 5: replaced by a connection that has not said hello yet
    old.connect(sock_path)
    expect_ui(w, "")
    u2 = Ui(version="2.0.0")  # ... which is itself replaced by a new UI
    expect_ui(w, "2.0.0")
    u3 = Ui(version="3.0.0")  # synced UI replaced: "" until its hello, then the new version
    expect_ui(w, "")
    expect_ui(w, "3.0.0")
    time.sleep(0.5)  # the old connections' close events must not clear it
    w.send_raw(9, b"mark")
    assert w.frame() == (10, b"mark"), "unexpected message after the new UI's version"
    bad = Ws()  # 6: unauthenticated agents get nothing
    bad.send(hello("wrong-token-99"))
    assert bad.recv(ui_info=True) == {"type": "error", "code": "auth_failed"}
    assert bad.recv(ui_info=True) is None
    pending = Ws()
    u4 = Ui(version="4.0.0")
    expect_ui(w, "")
    expect_ui(w, "4.0.0")
    pending.send_raw(9, b"mark")
    assert pending.frame() == (10, b"mark"), "a connection without hello must not receive ui.info"

    proc.terminate(); proc.wait(5)
    proc = start("")  # agent.token unset: everything is refused
    Ui()  # wait until the daemon is up
    assert rest("GET", "/api/config")[0] == 401
    w = Ws()
    w.send(hello())
    assert w.recv()["code"] == "auth_failed"
    assert TOKEN not in open(log_path).read(), "token leaked into the log"
    print("agent ok")
finally:
    if proc:
        proc.terminate()
        proc.wait(5)
