#!/usr/bin/env python3
"""Integration test: riserbotd fetches weather over HTTPS and verifies the server certificate.

Usage: test_weather_tls.py <path to riserbotd>
Flow:
    1 make a throw-away CA, a server certificate for 127.0.0.1 and an unrelated CA (openssl)
    2 start a fake Open-Meteo on HTTPS
    3 riserbotd trusting the right CA   -> data arrives
    4 riserbotd trusting the other CA   -> no request reaches the server
    5 riserbotd with a missing CA file  -> same
"""
import http.server, json, os, socket, ssl, subprocess, sys, tempfile, threading, time

exe = sys.argv[1]
tmp = tempfile.mkdtemp()
p = lambda name: os.path.join(tmp, name)


def openssl(*args):
    subprocess.run(["openssl", *args], check=True, capture_output=True)


def make_ca(name):
    openssl("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1", "-subj", "/CN=" + name,
            "-addext", "basicConstraints=critical,CA:TRUE", "-keyout", p(name + ".key"), "-out", p(name + ".crt"))


make_ca("ca")
make_ca("other")
with open(p("ext"), "w") as f:
    f.write("subjectAltName=IP:127.0.0.1\nbasicConstraints=CA:FALSE\nextendedKeyUsage=serverAuth\n")
openssl("req", "-newkey", "rsa:2048", "-nodes", "-subj", "/CN=127.0.0.1", "-keyout", p("srv.key"), "-out", p("srv.csr"))
openssl("x509", "-req", "-in", p("srv.csr"), "-CA", p("ca.crt"), "-CAkey", p("ca.key"), "-CAcreateserial",
        "-days", "1", "-extfile", p("ext"), "-out", p("srv.crt"))

requests = []


class Fake(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        requests.append(self.path)
        body = {"utc_offset_seconds": 28800, "current": {"temperature_2m": 21, "apparent_temperature": 20, "relative_humidity_2m": 50, "weather_code": 0},
                "daily": {"time": [int(time.time())], "weather_code": [0], "temperature_2m_max": [2], "temperature_2m_min": [1]}}
        data = json.dumps(body).encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


class Server(http.server.ThreadingHTTPServer):
    def handle_error(self, request, client_address):
        pass  # failed handshakes are what cases 4 and 5 expect


ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ctx.load_cert_chain(p("srv.crt"), p("srv.key"))
server = Server(("127.0.0.1", 0), Fake)
server.socket = ctx.wrap_socket(server.socket, server_side=True, do_handshake_on_connect=False)
threading.Thread(target=server.serve_forever, daemon=True).start()


def free_port():
    with socket.socket() as t:
        t.bind(("127.0.0.1", 0))
        return t.getsockname()[1]


def fetches(ca_file):
    """Run riserbotd for a few seconds; return (requests seen by the server, cache written?)."""
    requests.clear()
    cache = p("cache.json")
    if os.path.exists(cache):
        os.unlink(cache)
    with open(p("config.json"), "w") as f:
        json.dump({}, f)
    env = dict(os.environ, RISERBOT_SOCK=p("ui.sock"), RISERBOT_CONFIG=p("config.json"), RISERBOT_WEATHER_CACHE=cache,
               RISERBOT_AGENT_URL="http://127.0.0.1:%d" % free_port(), RISERBOT_WEATHER_CA=ca_file,
               RISERBOT_WEATHER_URL="https://127.0.0.1:%d" % server.server_port, RISERBOT_AIR_URL="")
    proc = subprocess.Popen([exe], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for _ in range(40):
            if os.path.exists(cache):
                break
            time.sleep(0.1)
        assert proc.poll() is None, "riserbotd died"
        return len(requests), os.path.exists(cache)
    finally:
        proc.terminate()
        proc.wait(5)


assert fetches(p("ca.crt")) == (1, True), "trusted certificate: the request succeeds"
assert fetches(p("other.crt")) == (0, False), "untrusted certificate: nothing may be sent"
assert fetches(p("missing.crt")) == (0, False), "no CA bundle: fail closed"
print("weather tls ok")
