#!/usr/bin/env python3
"""Integration test: todo.list from the desktop agent -> riserbotd -> UI socket.

Usage: test_todo.py <path to riserbotd>
Every case starts its own riserbotd, so a list cached by one case cannot leak into the next.
    1 nothing received yet -> no todo.list in the snapshot
    2 one frame / two frames -> one todo.list, in the order received, dueMs only when sent
    3 an empty list clears the cached list (a fresh UI sees it too)
    4 rejected frames (bad fields, 51 items, 30+30 items, bad titles, seq gap) -> bad_args, the old list stays
    5 title limits: 80 UTF-16 units accepted, 81 rejected (CJK and 4-byte emoji)
    6 a new seq 0 replaces a half-received batch
    7 a disconnect in the middle of a batch is dropped; the list survives the disconnect
    8 a restart does not bring the list back (memory only)
    9 titles never reach the log, not even in rejected frames
"""
import base64, json, os, socket, struct, subprocess, sys, tempfile, time

exe = sys.argv[1]
TOKEN = "dev-token-1234"
SECRETS = ("機密待辦", "週報", "Secret todo")
DUE = 1797386400000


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

    def snapshot_todo(self):
        found = [m for m in self.snapshot if m["type"] == "todo.list"]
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


def todo(title, priority="normal", status="todo", dueMs=None):
    o = {"title": title, "priority": priority, "status": status}
    if dueMs is not None:
        o["dueMs"] = dueMs
    return o


def frame(todos, seq=0, last=True, **kw):
    return dict({"type": "todo.list", "seq": seq, "last": last, "todos": todos}, **kw)


def list_msg(todos):
    return {"type": "todo.list", "todos": todos}


# In received order, not sorted by priority.
SAMPLE = [todo("Write report", "urgent", "inProgress", DUE), todo("Buy milk", "low")]


def case_nothing_received(srv):
    ui = srv.ui()
    assert ui.snapshot_todo() is None, ui.snapshot


def case_single_frame(srv):
    a, ui = srv.agent(), srv.ui()
    a.send(frame(SAMPLE))
    assert ui.until("todo.list") == list_msg(SAMPLE)
    assert srv.ui().snapshot_todo() == list_msg(SAMPLE)


def case_multi_frame(srv):
    a, ui = srv.agent(), srv.ui()
    a.send(frame(SAMPLE[:1], seq=0, last=False))
    assert ui.until("todo.list", timeout=1) is None, "half a batch must not reach the UI"
    a.send(frame(SAMPLE[1:], seq=1))
    assert ui.until("todo.list") == list_msg(SAMPLE)


def case_empty_clears(srv):
    a, ui = srv.agent(), srv.ui()
    a.send(frame(SAMPLE))
    assert ui.until("todo.list") == list_msg(SAMPLE)
    a.send(frame([]))
    assert ui.until("todo.list") == list_msg([])
    assert srv.ui().snapshot_todo() == list_msg([])


def case_rejected_keeps_old(srv):
    a, ui = srv.agent(), srv.ui()
    a.send(frame(SAMPLE))
    assert ui.until("todo.list") == list_msg(SAMPLE)
    secret = SECRETS[0]
    bad = [
        frame([todo(secret, dueMs=-1)]),
        frame([todo(secret, dueMs=1.5)]),
        frame([todo(secret, priority="critical")]),
        frame([todo(secret, status="done")]),
        frame([dict(todo(secret), id=1)]),
        frame([todo(secret)], extra=1),
        frame([todo("t%d" % i) for i in range(51)]),
        frame([todo(""), ]),
        frame([todo("字" * 81)]),
        frame([todo("tab\there")]),
        json.dumps(frame([todo("caf\u00e9")]), ensure_ascii=True),  # \u escapes: the sender must write raw UTF-8
    ]
    for b in bad:
        a.refused(b)
    # 30 + 30 over two frames: 60 in one batch
    a.send(frame([todo("x%d" % i) for i in range(30)], seq=0, last=False))
    a.refused(frame([todo("y%d" % i) for i in range(30)], seq=1))
    # seq gap: 0 then 2
    a.send(frame([todo("p")], seq=0, last=False))
    a.refused(frame([todo("q")], seq=2))
    assert ui.until("todo.list", timeout=1) is None, "nothing above may change what the UI shows"
    assert srv.ui().snapshot_todo() == list_msg(SAMPLE)


def case_title_limits(srv):
    a, ui = srv.agent(), srv.ui()
    ok = [todo("字" * 80), todo("🎮" * 40)]  # 80 UTF-16 units each
    a.send(frame(ok))
    assert ui.until("todo.list") == list_msg(ok)
    a.refused(frame([todo("🎮" * 41)]))  # 82 units
    assert ui.until("todo.list", timeout=1) is None


def case_new_batch_replaces_partial(srv):
    a, ui = srv.agent(), srv.ui()
    a.send(frame([todo("old half")], seq=0, last=False))
    a.send(frame([todo("new one")], seq=0))
    assert ui.until("todo.list") == list_msg([todo("new one")])


def case_disconnect_midbatch_keeps(srv):
    a, ui = srv.agent(), srv.ui()
    a.send(frame(SAMPLE))
    assert ui.until("todo.list") == list_msg(SAMPLE)
    a.send(frame([todo("half")], seq=0, last=False))
    time.sleep(0.3)
    a.close()
    time.sleep(0.5)
    a = srv.agent()
    a.refused(frame([todo("tail")], seq=1))  # the half batch is gone
    assert ui.until("todo.list", timeout=1) is None
    a.close()
    time.sleep(0.5)
    assert srv.ui().snapshot_todo() == list_msg(SAMPLE), "a normal disconnect keeps the last list"


def case_restart_not_persisted(srv):
    a = srv.agent()
    a.send(frame(SAMPLE))
    time.sleep(0.3)
    srv.stop()
    srv.start()
    assert srv.ui().snapshot_todo() is None, "the cache is memory only"


def case_rejected_title_not_logged(srv):
    a = srv.agent()
    a.refused(frame([todo(SECRETS[1], priority="critical")]))
    a.refused(frame([todo(SECRETS[2] + "\\u00e9", status="done")]))
    a.send(frame([todo(SECRETS[1])], seq=0, last=False))
    a.refused(frame([todo(SECRETS[2])], seq=2))


CASES = [case_nothing_received, case_single_frame, case_multi_frame, case_empty_clears, case_rejected_keeps_old,
         case_title_limits, case_new_batch_replaces_partial, case_disconnect_midbatch_keeps, case_restart_not_persisted,
         case_rejected_title_not_logged]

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
        assert secret not in log, "todo title leaked into the log"
print("todo ok")
