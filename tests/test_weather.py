#!/usr/bin/env python3
"""Integration test: riserbotd against a fake Open-Meteo on localhost.

Usage: test_weather.py <path to riserbotd>
Flow:
    1 start a fake Open-Meteo (answers are switched by the test) and riserbotd pointed at it
    2 no setup needed -> one request -> current / forecast / updated
    3 failures (500, null in the forecast, HTML) -> stale, old data kept
    4 settings change during a slow request -> only the new result is used
    5 restart without a server -> cached data, stale
"""
import http.server, json, os, signal, socket, subprocess, sys, tempfile, threading, time
from urllib.parse import parse_qs, urlparse

exe = sys.argv[1]
tmp = tempfile.mkdtemp()
sock_path, cfg_path = os.path.join(tmp, "frontend.sock"), os.path.join(tmp, "config.json")
cache_path, log_path = os.path.join(tmp, "weather-cache.json"), os.path.join(tmp, "riserbotd.log")

requests = []                       # (path, query dict) of /v1/forecast
air_requests = []
mode = {"temp": 27.4, "status": 200, "null": False, "html": False, "delay": 0, "aqi": 42, "air_html": False}


class Fake(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        u = urlparse(self.path)
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        m = dict(mode)
        if u.path == "/v1/air-quality":   # the air quality host (same fake server): its own answer, not counted in `requests`
            air_requests.append(q)
            data = b"<html>x</html>" if mode["air_html"] else json.dumps({"current": {"time": 1, "us_aqi": mode["aqi"], "pm2_5": 9.5, "pm10": None}}).encode()
            self.send_response(200)
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        requests.append((u.path, q))
        time.sleep(m["delay"])
        temp = 11.5 if q.get("latitude", "").startswith("24.") else m["temp"]
        status = m["status"] if u.path == "/v1/forecast" else 404
        body = {"utc_offset_seconds": 28800,
                "current": {"time": int(time.time()), "temperature_2m": temp, "apparent_temperature": 30.1, "relative_humidity_2m": 72, "weather_code": 3},
                "daily": {"time": [int(time.time())], "weather_code": [0],
                          "temperature_2m_max": [None if m["null"] else 25], "temperature_2m_min": [20],
                          "sunrise": [int(time.time()) - 20000], "sunset": [int(time.time()) + 20000]},
                "hourly": {"time": [int(time.time()) + 3600 * i for i in range(1, 9)], "temperature_2m": [27, 26, 25, 24, 23, 22, 21, 20],
                           "weather_code": [3, 3, 61, 61, 0, 0, 0, 0],
                           "precipitation_probability": [5, 10, 70, 60, 20, 0, 0, None]}}
        data = b"<html>Sign in</html>" if m["html"] else json.dumps(body, ensure_ascii=False).encode()
        try:
            self.send_response(status)
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
        except (BrokenPipeError, ConnectionResetError):
            pass


def free_port():
    with socket.socket() as t:
        t.bind(("127.0.0.1", 0))
        return t.getsockname()[1]


server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Fake)
threading.Thread(target=server.serve_forever, daemon=True).start()
env = dict(os.environ, RISERBOT_SOCK=sock_path, RISERBOT_CONFIG=cfg_path, RISERBOT_DEBUG="1",
           RISERBOT_AGENT_URL="http://127.0.0.1:%d" % free_port(), RISERBOT_WEATHER_CACHE=cache_path,
           RISERBOT_WEATHER_URL="http://127.0.0.1:%d" % server.server_port, RISERBOT_AIR_URL="http://127.0.0.1:%d" % server.server_port)


def start():
    with open(log_path, "ab") as log:
        return subprocess.Popen([exe], env=env, stdout=log, stderr=log)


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
        self.buf = b""
        self.send({"type": "hello", "proto": 1, "client": "riserbot-frontend"})
        self.snapshot = []
        while True:
            m = self.recv()
            if m["type"] == "sync.done":
                break
            self.snapshot.append(m)

    def send(self, obj):
        self.s.sendall(json.dumps(obj).encode() + b"\n")

    def recv(self, timeout=5):
        self.s.settimeout(timeout)
        while b"\n" not in self.buf:
            d = self.s.recv(65536)
            assert d, "connection closed"
            self.buf += d
        line, self.buf = self.buf.split(b"\n", 1)
        return json.loads(line)

    def until(self, typ, timeout=8):
        end = time.time() + timeout
        while time.time() < end:
            try:
                m = self.recv(max(0.1, end - time.time()))
            except socket.timeout:
                break
            if m["type"] == typ:
                return m
        raise AssertionError(f"no {typ} within {timeout}s")

    def set(self, values):
        self.send({"type": "config.set", "values": values})

    def refresh(self):
        self.send({"type": "weather.refresh"})


def weather_in(snapshot):
    return {m["type"]: m for m in snapshot if m["type"].startswith("weather.")}


mode["delay"] = 1.5                 # the first fetch starts at once; let the client connect before it ends
proc = start()
try:
    c = Client()
    mode["delay"] = 0
    m = c.until("weather.current")
    assert m == {"type": "weather.current", "temp": 27.4, "feels": 30.1, "humidity": 72, "condition": "cloudy", "description": "Overcast"}, m
    assert len(c.until("weather.forecast")["days"]) == 1
    hourly = c.until("weather.hourly")
    assert [h["temp"] for h in hourly["hours"]] == [27, 26, 25, 24, 23, 22, 21, 20] and hourly["hours"][2]["code"] == "rain", hourly
    assert [h["rain"] for h in hourly["hours"]] == [5, 10, 70, 60, 20, 0, 0, None], hourly
    sun = c.until("weather.sun")
    assert abs(sun["sunriseMs"] / 1000 - (time.time() - 20000)) < 30 and abs(sun["sunsetMs"] / 1000 - (time.time() + 20000)) < 30, sun
    u = c.until("weather.updated")
    assert u["stale"] is False and abs(u["updatedMs"] / 1000 - time.time()) < 30, u
    air = c.until("weather.air")        # the second request, to the air quality host
    assert air == {"type": "weather.air", "aqi": 42, "pm25": 9.5, "pm10": None}, air
    assert air_requests and air_requests[-1]["current"] == "us_aqi,pm2_5,pm10" and air_requests[-1]["latitude"] == "25.0330", air_requests
    c = Client()                         # a new connection replaces the old one; the snapshot carries the air quality too
    assert weather_in(c.snapshot)["weather.air"]["aqi"] == 42
    assert requests == [("/v1/forecast", {
        "latitude": "25.0330", "longitude": "121.5650",
        "current": "temperature_2m,apparent_temperature,relative_humidity_2m,weather_code",
        "daily": "weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset",
        "hourly": "temperature_2m,weather_code,precipitation_probability", "forecast_hours": "14",
        "timezone": "auto", "timeformat": "unixtime", "forecast_days": "6"})], requests

    requests.clear()
    c.set({"locale": "zh_TW"})
    assert c.until("weather.current")["description"] == "陰"
    assert c.until("weather.updated")["stale"] is False
    assert len(requests) == 1, requests

    # server error, incomplete forecast, captive portal: old data is kept
    for failure in ({"status": 500}, {"null": True}, {"html": True}):
        mode.update(temp=3.0, **failure)
        c = Client()
        c.refresh()
        assert c.until("weather.updated")["stale"] is True, failure
        c = Client()
        snap = weather_in(c.snapshot)
        assert snap["weather.current"]["temp"] == 27.4 and snap["weather.updated"]["stale"] is True, (failure, snap)
        mode.update(temp=27.4, status=200, null=False, html=False)
        c.refresh()
        while c.until("weather.updated")["stale"]:
            pass

    # the location changes while a request is in flight
    mode.update(delay=1.5)
    c.refresh()
    time.sleep(0.6)
    c.set({"weather.lat": 24.147})
    seen = []
    while True:
        m = c.recv(12)
        if m["type"] == "weather.current":
            seen.append(m["temp"])
        if m["type"] == "weather.updated" and m["stale"] is False:
            break
    assert seen == [11.5], seen

    # the old response and the location change are handled in the same poll: the old response must not be used
    mode.update(delay=0)
    c.set({"weather.lat": 25.033})
    while c.until("weather.current")["temp"] != 27.4:
        pass
    time.sleep(0.5)
    mode.update(temp=5.0, delay=1.0)
    c.refresh()
    time.sleep(0.4)
    c = Client()                    # newer connection: mongoose serves it before the weather connection
    proc.send_signal(signal.SIGSTOP)
    time.sleep(1.5)                 # the fake server answers while riserbotd is paused
    c.set({"weather.lat": 24.147})
    time.sleep(0.3)
    mode.update(delay=0)
    proc.send_signal(signal.SIGCONT)
    seen = []
    while True:
        m = c.recv(12)
        if m["type"] == "weather.current":
            seen.append(m["temp"])
            if m["temp"] == 11.5:
                break
    assert seen == [11.5], seen

    # restart with no server: the cache is served, marked stale
    mode.update(delay=0)
    proc.terminate(); proc.wait(5)
    server.shutdown(); server.server_close()
    proc = start()
    snap = weather_in(Client().snapshot)
    assert snap["weather.current"]["temp"] == 11.5 and snap["weather.updated"]["stale"] is True, snap

    # switching language while offline re-renders the description, and the cache keeps it
    c = Client()
    c.set({"locale": "en"})
    assert c.until("weather.current", timeout=4)["description"] == "Overcast"
    proc.terminate(); proc.wait(5)
    proc = start()
    assert weather_in(Client().snapshot)["weather.current"]["description"] == "Overcast"
    print("weather ok")
finally:
    proc.terminate()
    proc.wait(5)
