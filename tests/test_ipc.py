#!/usr/bin/env python3
"""Integration test: start riserbotd on a temp socket, speak NDJSON to it.

Usage: test_ipc.py <path to riserbotd>
Flow (prints ==> [n/4]):
    1 temp dir + fake nmcli data (fake_nmcli.sh) -> start riserbotd on a temp socket
    2 connect, then exercise the protocol (status, scan, connect, forget ... with asserts)
    3 check riserbotd.log: started, and no Wi-Fi password leaked into it
    4 print "ipc ok"; the daemon is stopped in the finally block (any failed assert = non-zero exit)
"""
import json, os, socket, subprocess, sys, tempfile, time

exe = sys.argv[1]
tmp = tempfile.mkdtemp()
sock_path, cfg_path = os.path.join(tmp, "frontend.sock"), os.path.join(tmp, "config.json")
nm_dir = os.path.join(tmp, "nm")
os.mkdir(nm_dir)
log_path = os.path.join(tmp, "riserbotd.log")
log_dir = os.path.join(tmp, "logs")  # RISERBOT_LOG_DIR: dated riserbotd-*.log and ipc-*.log
fake_nmcli = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fake_nmcli.sh")
def free_port():
    with socket.socket() as t:
        t.bind(("127.0.0.1", 0))
        return t.getsockname()[1]


env = dict(os.environ, RISERBOT_AGENT_URL="http://127.0.0.1:%d" % free_port(), RISERBOT_WEATHER_URL="http://127.0.0.1:1", RISERBOT_AIR_URL="", RISERBOT_SOCK=sock_path, RISERBOT_CONFIG=cfg_path, RISERBOT_LOG_DIR=log_dir, RISERBOT_NMCLI=fake_nmcli,
           FAKE_NM_DIR=nm_dir, RISERBOT_DEBUG="1")


def put(name, text):
    with open(os.path.join(nm_dir, name), "w") as f:
        f.write(text)


def get(name):
    with open(os.path.join(nm_dir, name)) as f:
        return f.read()


def start():
    with open(log_path, "ab") as log:
        return subprocess.Popen([exe], env=env, stdout=log, stderr=log)


print("==> [1/4] Starting riserbotd on a temp socket")
put("device", "ethernet:unavailable\nwifi:connected\n")
put("wifi", "*:72:WPA2:Home\n :48:WPA2:Cafe\n")
put("profiles", "U1:802-11-wireless\n")
put("ssid_U1", "Home\n")
proc = start()


class Client:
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
            raise SystemExit("cannot connect")
        self.s.settimeout(3)
        self.buf = b""
        self.skip_status = False  # after the sync, the asynchronously pushed network.status is skipped by default

    def send(self, obj):
        self.s.sendall((obj if isinstance(obj, str) else json.dumps(obj, ensure_ascii=False)).encode() + b"\n")

    def recv(self):
        while True:
            m = self.recv_any()
            if not (self.skip_status and m and m["type"] == "network.status"):
                return m

    def recv_any(self):
        while b"\n" not in self.buf:
            d = self.s.recv(65536)
            if not d:
                return None
            self.buf += d
        line, self.buf = self.buf.split(b"\n", 1)
        return json.loads(line)

    def until(self, typ):
        while True:
            m = self.recv()
            assert m is not None, f"closed while waiting for {typ}"
            if m["type"] == typ:
                return m


def handshake(c):
    c.send({"type": "hello", "proto": 1, "client": "riserbot-frontend"})
    order = []
    while True:
        m = c.recv()
        order.append(m["type"])
        if m["type"] == "sync.done":
            c.skip_status = True
            return order


try:
    c = Client()
    # before hello
    c.send({"type": "pomodoro.start"})
    assert c.recv() == {"type": "error", "code": "not_ready"}
    assert handshake(c) == ["hello.ack", "config.snapshot", "network.status", "pc.connection", "pc.macros", "pomodoro.state", "system.update", "sync.done"]

    # bad input keeps the connection
    c.send("{not json")
    assert c.recv()["code"] == "bad_json"
    c.send({"type": "nope"})
    assert c.recv()["code"] == "bad_type"

    # config.set / config.changed, persisted with mode 0600
    c.send({"type": "config.set", "values": {"pomodoro.focus": 1, "pomodoro.short": 1}})
    m = c.recv()
    assert m == {"type": "config.changed", "values": {"pomodoro.focus": 1, "pomodoro.short": 1}}, m
    c.send({"type": "config.set", "values": {"pomodoro.focus": 0}})
    assert c.recv()["code"] == "bad_args"
    c.send({"type": "config.set", "values": {"agent.token": "dev-token-1234"}})
    assert c.recv()["values"] == {"agent.tokenSet": True}   # the UI learns the flag, never the value
    assert "dev-token-1234" in open(cfg_path).read()          # written to the file right away
    assert os.stat(cfg_path).st_mode & 0o777 == 0o600

    # pomodoro: start -> state pushes with a 60 s focus
    c.send({"type": "pomodoro.start"})
    m = c.until("pomodoro.state")
    assert m["state"] == "focus" and m["total"] == 60 and m["round"] == 1, m
    c.send({"type": "pomodoro.pause"})
    m = c.until("pomodoro.state")
    while m["state"] != "paused":
        m = c.until("pomodoro.state")
    c.send({"type": "pomodoro.stop"})
    while m["state"] != "idle":
        m = c.until("pomodoro.state")

    # config.reset -> config.snapshot with defaults, secret flag kept
    c.send({"type": "config.reset"})
    m = c.until("config.snapshot")
    assert m["values"]["pomodoro.focus"] == 25 and m["values"]["agent.tokenSet"] is True

    # a line over 64 KiB closes the connection with too_large
    c.s.sendall(b"x" * (70 * 1024))
    assert c.until("error")["code"] == "too_large"
    assert c.recv() is None

    # a new connection replaces the old one; the snapshot is sent again (restart-safe)
    a = Client()
    handshake(a)
    b = Client()
    assert handshake(b)[0] == "hello.ack"
    a.s.settimeout(3)
    assert a.recv() is None, "old client should be closed"

    # wrong proto
    d = Client()
    d.send({"type": "hello", "proto": 2, "client": "riserbot-frontend"})
    assert d.recv()["code"] == "proto_mismatch"
    assert d.recv() is None

    # config survives a daemon restart
    proc.terminate(); proc.wait(5)
    assert not os.path.exists(sock_path)
    proc = start()
    e = Client()
    e.send({"type": "hello", "proto": 1, "client": "riserbot-frontend"})
    assert e.until("config.snapshot")["values"]["agent.tokenSet"] is True
    # network: scan -> result, then list
    handshake_rest = e.until("sync.done")
    e.skip_status = True
    e.send({"type": "network.scan"})
    assert e.recv() == {"type": "network.result", "op": "scan", "ok": True, "code": "ok"}
    m = e.recv()
    assert m["type"] == "network.list" and m["scanning"] is False, m
    assert m["networks"][0] == {"ssid": "Home", "signal": 72, "security": "psk", "saved": True, "active": True}, m

    # bad arguments
    for bad in ({"type": "network.connect"}, {"type": "network.connect", "ssid": "Cafe", "password": "1234567"},
                {"type": "network.connect", "ssid": "Cafe", "password": ""},
                {"type": "network.connect", "ssid": "Cafe", "password": 12345678},
                {"type": "network.connect", "ssid": "x" * 33}, {"type": "network.forget", "ssid": ""}):
        e.send(bad)
        assert e.recv() == {"type": "error", "code": "bad_args"}, bad

    # the password reaches nmcli's stdin unchanged; a second operation answers busy; the loop keeps running
    secret = 'p"w\\ 1234'
    put("sleep", "2")
    started = time.time()
    e.send({"type": "network.connect", "ssid": "Cafe", "password": secret})
    e.send({"type": "network.scan"})
    assert e.recv() == {"type": "network.result", "op": "scan", "ok": False, "code": "busy"}
    e.send({"type": "pomodoro.start"})
    assert e.recv()["type"] == "pomodoro.state"
    assert time.time() - started < 1
    e.send({"type": "pomodoro.stop"})
    m = e.until("network.result")
    assert m == {"type": "network.result", "op": "connect", "ssid": "Cafe", "ok": True, "code": "ok"}, m
    assert e.until("network.list")
    assert get("stdin.log") == secret + "\n"

    # while a worker is running, replacing the UI connection still closes the old one
    e.send({"type": "network.connect", "ssid": "家:裡", "password": "secret-zh-1"})
    time.sleep(0.3)
    f = Client()
    handshake(f)
    e.s.settimeout(1)
    assert e.recv() is None, "old client should be closed"
    m = f.until("network.result")
    assert m["ssid"] == "家:裡", m
    f.until("network.list")
    os.unlink(os.path.join(nm_dir, "sleep"))

    # status is pushed when it changes, and only then
    f.skip_status = False
    put("wifi", "*:33:WPA2:Elsewhere\n")
    f.s.settimeout(7)
    m = f.until("network.status")
    while m["ssid"] != "Elsewhere":
        m = f.until("network.status")
    assert m == {"type": "network.status", "connected": True, "wired": False, "ssid": "Elsewhere", "signal": 33}, m
    f.s.settimeout(6)
    try:
        extra = f.recv()
        raise AssertionError(f"unexpected push: {extra}")
    except socket.timeout:
        pass

    f.send({"type": "network.forget", "ssid": "Home"})
    assert f.until("network.result")["ok"] is True

    print("==> [3/4] Checking the daemon log")
    import glob
    def slurp(pattern):
        out = b""
        for p in sorted(glob.glob(os.path.join(log_dir, pattern))):
            with open(p, "rb") as f:
                out += f.read()
        return out
    text = slurp("riserbotd-*.log")
    assert b"riserbotd up" in text
    assert secret.encode() not in text and b"secret-zh-1" not in text
    # IPC log: both directions, secrets masked, nothing leaks anywhere in the log dir
    ipc = slurp("ipc-*.log")
    assert b' <- {"type":"hello"' in ipc or b'<- {"type": "hello"' in ipc, ipc[:300]
    assert b"-> {" in ipc and b"hello.ack" in ipc
    assert b'"agent.token":"***"' in ipc or b'"agent.token": "***"' in ipc
    for name in os.listdir(log_dir):
        with open(os.path.join(log_dir, name), "rb") as f:
            data = f.read()
        assert b"dev-token-1234" not in data and secret.encode() not in data and b"secret-zh-1" not in data, name
    print("==> [4/4] Done")
    print("ipc ok")
finally:
    proc.terminate()
    proc.wait(5)
