#!/usr/bin/env python3
"""Integration test: desktop agent channel (/ws/agent) and REST /api/config of riserbotd.

Usage: test_agent.py <path to riserbotd>
Flow (prints ==> [n/5]):
    1 temp dir, config with agent.token, riserbotd on 127.0.0.1:<free port> (bind failure = test failure)
    2 handshake failures: wrong / unset token, wrong proto, bad hello, oversize frame, 5 s without hello
    3 good flow: status -> UI socket gets pc.connection then pc.stats; bad status keeps the connection;
      ping -> pong; a second authenticated agent replaces the first; a wrong-token one does not
    4 offline: no status for 5 s -> UI gets all-zero pc.stats then pc.connection offline; UI reconnect snapshot
    5 REST /api/config: 401 without token, GET, POST (UI gets config.changed), 400 for agent.token and bad values
Prints "agent ok"; any failed assert exits non-zero.
"""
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
env = dict(os.environ, RISERBOT_AGENT_URL="http://127.0.0.1:%d" % port, RISERBOT_SOCK=sock_path, RISERBOT_CONFIG=cfg_path)


def start(token):
    with open(cfg_path, "w") as f:
        json.dump({"agent.token": token} if token else {}, f)
    with open(log_path, "ab") as log:
        return subprocess.Popen([exe], env=env, stdout=log, stderr=log)


class Ui:  # NDJSON client of the UI socket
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
            raise SystemExit("cannot connect to the UI socket (riserbotd failed to start?)")
        self.s.settimeout(8)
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
            if m["type"].startswith("pc.") or m["type"] == "config.changed":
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
        self.send_raw(1, (o if isinstance(o, str) else json.dumps(o)).encode())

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

    def recv(self):
        while True:
            f = self.frame()
            if f is None:
                return None
            if f[0] == 1:
                return json.loads(f[1])
            if f[0] == 8:
                return None


def hello(token=TOKEN, **kw):
    return dict({"type": "hello", "proto": 1, "client": "riserbot-desktop", "token": token}, **kw)


STATUS = {"type": "status", "cpu": 35.5, "gpu": 20, "ramUsedGB": 24.5, "ramTotalGB": 64, "diskUsedGB": 1024,
          "diskTotalGB": 4096, "down": 1.5, "up": 0.3, "cpuTemp": 52, "gpuTemp": None}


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
    print("==> [1/5] Starting riserbotd with agent.token set")
    proc = start(TOKEN)
    ui = Ui()
    assert [m["type"] for m in ui.snapshot] == ["hello.ack", "config.snapshot", "network.status", "pc.connection",
                                                 "pomodoro.state", "sync.done"], ui.snapshot
    assert ui.snapshot[3] == {"type": "pc.connection", "online": False, "waking": False}
    assert ui.snapshot[1]["values"]["agent.tokenSet"] is True and "agent.token" not in ui.snapshot[1]["values"]

    print("==> [2/5] Handshake failures")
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

    print("==> [3/5] Status flow, replacement, ping")
    a = Ws()
    a.send(hello(version="test"))
    assert a.recv() == {"type": "hello.ack", "proto": 1, "version": "0.1.0"}
    a.send(STATUS)
    assert ui.next_pc() == {"type": "pc.connection", "online": True, "waking": False}
    m = ui.next_pc()
    assert m["type"] == "pc.stats" and m["cpu"] == 35.5 and m["cpuTemp"] == 52 and m["gpuTemp"] is None, m
    a.send(dict(STATUS, cpu=200))  # invalid: bad_args, connection stays, UI sees nothing
    assert a.recv()["code"] == "bad_args"
    a.send(dict(STATUS, cpu=10))
    assert ui.next_pc()["cpu"] == 10.0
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
    b.send(dict(STATUS, cpu=12))
    m = ui.next_pc()
    assert m["type"] == "pc.stats" and m["cpu"] == 12.0, m

    print("==> [4/5] Offline after 5 s without status; reconnect snapshot")
    ui2 = Ui()
    assert ui2.snapshot[3]["online"] is True and ui2.snapshot[4]["type"] == "pc.stats", ui2.snapshot
    m = ui2.next_pc()
    assert m["type"] == "pc.stats" and m["cpu"] == 0 and m["cpuTemp"] is None, m
    assert ui2.next_pc() == {"type": "pc.connection", "online": False, "waking": False}
    assert b.recv() is None
    ui3 = Ui()
    assert ui3.snapshot[3] == {"type": "pc.connection", "online": False, "waking": False} and len(ui3.snapshot) == 6

    print("==> [5/5] REST /api/config")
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
