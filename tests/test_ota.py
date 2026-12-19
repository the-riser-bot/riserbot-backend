#!/usr/bin/env python3
"""Integration test: system.update from a fake SWUpdate progress socket, and ui.lock -> backlight.

Usage: test_ota.py <path to riserbotd>
Flow (prints ==> [n/4]):
    1 fake SWUpdate progress socket + fake backlight node, start riserbotd with both
    2 UI connects: the snapshot ends with system.update idle; the fake sends ack + a download, two install steps, SUCCESS
      -> the UI sees updating (percent follows), then done 100
    3 a second update fails -> failed; a wrong API version is dropped without a crash
    4 ui.lock true -> backlight 30% (77 of 255), false -> back; closing the UI while locked also restores it; print "ota ok"
"""
import json, os, socket, struct, subprocess, sys, tempfile, time

exe = sys.argv[1]
tmp = tempfile.mkdtemp()
sock_path, cfg_path, prog_path = (os.path.join(tmp, n) for n in ("frontend.sock", "config.json", "swupdateprog"))
bl_dir = os.path.join(tmp, "backlight", "0-0045")
os.makedirs(bl_dir)
br_path = os.path.join(bl_dir, "brightness")
with open(os.path.join(bl_dir, "max_brightness"), "w") as f:
    f.write("255\n")
with open(br_path, "w") as f:
    f.write("0\n")


def free_port():
    with socket.socket() as t:
        t.bind(("127.0.0.1", 0))
        return t.getsockname()[1]


env = dict(os.environ, RISERBOT_AGENT_URL="http://127.0.0.1:%d" % free_port(), RISERBOT_WEATHER_URL="http://127.0.0.1:1", RISERBOT_AIR_URL="",
           RISERBOT_SOCK=sock_path, RISERBOT_CONFIG=cfg_path, RISERBOT_OTA_SOCK=prog_path,
           RISERBOT_BACKLIGHT=os.path.join(tmp, "backlight"), RISERBOT_NMCLI="/bin/false")

ST = dict(IDLE=0, START=1, RUN=2, SUCCESS=3, FAILURE=4, DOWNLOAD=5, DONE=6)


def progress(status, dwl=0, nsteps=0, step=0, cur=0, api=2):
    # struct progress_msg of SWUpdate API 2.0: 2416 bytes (offsets in src/ota_parse.c)
    return struct.pack("<IIIxxxxQIII256s64sII2048sxxxx", api << 16, ST[status], dwl, 0, nsteps, step, cur, b"", b"", 0, 0, b"")


assert len(progress("IDLE")) == 2416
ACK = struct.pack("<I4s", 2 << 16, b"ACK\0")


def brightness():
    with open(br_path) as f:
        text = f.read().strip()
    return int(text) if text else -1     # riserbotd truncates then writes: an empty read is a moment in between


def wait(cond, what, timeout=6):
    end = time.time() + timeout
    while time.time() < end:
        if cond():
            return
        time.sleep(0.05)
    raise SystemExit("timeout: " + what)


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
            raise SystemExit("cannot connect")
        self.s.settimeout(8)
        self.buf = b""
        self.send({"type": "hello", "proto": 1, "client": "riserbot-frontend"})
        self.snapshot = []
        while True:
            m = self.recv()
            self.snapshot.append(m)
            if m["type"] == "sync.done":
                break

    def send(self, obj):
        self.s.sendall(json.dumps(obj).encode() + b"\n")

    def recv(self):
        while b"\n" not in self.buf:
            d = self.s.recv(65536)
            if not d:
                raise SystemExit("riserbotd closed the UI connection")
            self.buf += d
        line, self.buf = self.buf.split(b"\n", 1)
        return json.loads(line)

    def next_update(self):
        while True:
            m = self.recv()
            if m["type"] == "system.update":
                return (m["state"], m["percent"])


print("==> [1/4] Starting riserbotd with a fake SWUpdate socket and backlight")
srv = socket.socket(socket.AF_UNIX)
srv.bind(prog_path)
srv.listen(1)
srv.settimeout(10)
log = open(os.path.join(tmp, "riserbotd.log"), "ab")
proc = subprocess.Popen([exe], env=env, stdout=log, stderr=log)
try:
    print("==> [2/4] Download, two install steps, success")
    ui = Ui()
    assert ui.snapshot[-2] == {"type": "system.update", "state": "idle", "percent": 0}, ui.snapshot
    conn, _ = srv.accept()          # riserbotd connects (retries every 2 s)
    conn.sendall(ACK)
    conn.sendall(progress("DOWNLOAD", dwl=40))
    assert ui.next_update() == ("updating", 40)
    conn.sendall(progress("START"))
    assert ui.next_update() == ("updating", 0)
    conn.sendall(progress("RUN", nsteps=2, step=1, cur=50))
    assert ui.next_update() == ("updating", 25)
    conn.sendall(progress("RUN", nsteps=2, step=1, cur=50))     # same value again: nothing is pushed
    conn.sendall(progress("RUN", nsteps=2, step=2, cur=100))
    assert ui.next_update() == ("updating", 100)
    conn.sendall(progress("SUCCESS") + progress("DONE") + progress("IDLE"))
    assert ui.next_update() == ("done", 100)
    ui.s.close()                    # a UI that connects later (a new connection replaces the old one) still learns the state
    ui = Ui()
    assert ui.snapshot[-2] == {"type": "system.update", "state": "done", "percent": 100}, ui.snapshot

    print("==> [3/4] A failed update, then a wrong API version")
    conn.sendall(progress("START") + progress("RUN", nsteps=1, step=1, cur=10) + progress("FAILURE") + progress("DONE"))
    seen = [ui.next_update() for _ in range(3)]
    assert seen == [("updating", 0), ("updating", 10), ("failed", 0)], seen
    conn.sendall(progress("START", api=9))          # not our API: connection dropped, riserbotd keeps running
    time.sleep(0.5)
    assert proc.poll() is None
    conn.close()

    print("==> [4/4] ui.lock lowers the backlight and every way out restores it")
    wait(lambda: brightness() > 77, "backlight written")
    normal = brightness()
    ui.send({"type": "ui.lock", "locked": True})
    wait(lambda: brightness() == 77, "locked brightness 30%")
    ui.send({"type": "ui.lock", "locked": False})
    wait(lambda: brightness() == normal, "brightness restored")
    ui.send({"type": "ui.lock", "locked": True})
    wait(lambda: brightness() == 77, "locked again")
    ui.s.close()                                    # UI gone while locked
    wait(lambda: brightness() == normal, "brightness restored after the UI disconnected")
    ui3 = Ui()
    ui3.send({"type": "ui.lock", "locked": "yes"})  # not a boolean
    assert ui3.recv() == {"type": "error", "code": "bad_args"}
    print("ota ok")
finally:
    proc.terminate()
    proc.wait(timeout=5)
