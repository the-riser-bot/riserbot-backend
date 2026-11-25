#!/usr/bin/env python3
"""Integration test: start riserbotd on a temp socket, speak NDJSON to it."""
import json, os, socket, subprocess, sys, tempfile, time

exe = sys.argv[1]
tmp = tempfile.mkdtemp()
sock_path, cfg_path = os.path.join(tmp, "frontend.sock"), os.path.join(tmp, "config.json")
env = dict(os.environ, RISERBOT_SOCK=sock_path, RISERBOT_CONFIG=cfg_path)
proc = subprocess.Popen([exe], env=env, stderr=subprocess.DEVNULL)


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

    def send(self, obj):
        self.s.sendall((obj if isinstance(obj, str) else json.dumps(obj)).encode() + b"\n")

    def recv(self):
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
            return order


try:
    c = Client()
    # before hello
    c.send({"type": "pomodoro.start"})
    assert c.recv() == {"type": "error", "code": "not_ready"}
    assert handshake(c) == ["hello.ack", "config.snapshot", "pomodoro.state", "sync.done"]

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
    c.send({"type": "config.set", "values": {"weather.apiKey": "abc"}})
    assert c.recv()["values"] == {}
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
    assert m["values"]["pomodoro.focus"] == 25 and m["values"]["weather.apiKeySet"] is True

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
    proc = subprocess.Popen([exe], env=env, stderr=subprocess.DEVNULL)
    e = Client()
    e.send({"type": "hello", "proto": 1, "client": "riserbot-frontend"})
    assert e.until("config.snapshot")["values"]["weather.apiKeySet"] is True
    print("ipc ok")
finally:
    proc.terminate()
    proc.wait(5)
