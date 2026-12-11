"""Exercise the release executable over loopback HTTP and verified HTTPS."""

import os
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
import ssl
import subprocess
import sys
import tempfile
from threading import Thread


class LaneHandler(BaseHTTPRequestHandler):
    duty = b'{"code":0,"data":{"loginStatus":"0"}}'

    def log_message(self, *_args):
        pass

    def do_POST(self):
        payload = self.rfile.read(int(self.headers["Content-Length"]))
        if self.path == "/api/status" and payload == b"{}":
            self.send_response(200)
            self.end_headers()
            self.wfile.write(self.duty)
        elif self.path == "/report" and payload == b'{"findings":0}':
            self.do_HEAD()
        else:
            self.send_error(400)

    def do_HEAD(self):
        if self.path == "/report" and self.headers.get("X-DiskSonde-Token") == "F" * 64:
            self.send_response(204)
            self.end_headers()
        else:
            self.send_error(401)


def execute(*args, expected=0, input_bytes=b"", output=None):
    env = dict(os.environ, HTTP_PROXY="http://127.0.0.1:1",
               HTTPS_PROXY="http://127.0.0.1:1", NO_PROXY="")
    result = subprocess.run([*sys.argv[1:], "--lane-http", *args], input=input_bytes,
                            capture_output=True, env=env, timeout=10)
    assert result.returncode == expected, result
    if output is not None:
        assert result.stdout.strip() == output, result


def main():
    with tempfile.TemporaryDirectory() as workdir:
        root = Path(workdir)
        cert = root / "server.pem"
        key = root / "key.pem"
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                        "-days", "1", "-subj", "/CN=DiskSonde self-test",
                        "-addext", "subjectAltName=IP:127.0.0.1",
                        "-keyout", str(key), "-out", str(cert)],
                       check=True, capture_output=True, timeout=10)
        with HTTPServer(("127.0.0.1", 10000), LaneHandler) as duty_server, \
                HTTPServer(("127.0.0.1", 0), LaneHandler) as report_server:
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.load_cert_chain(cert, key)
            report_server.socket = context.wrap_socket(report_server.socket, server_side=True)
            servers = [duty_server, report_server]
            for server in servers:
                Thread(target=server.serve_forever, daemon=True).start()
            try:
                execute("available")
                execute("duty")
                LaneHandler.duty = b'{"code":0,"data":{"loginStatus":"1"}}'
                execute("duty", expected=1)
                LaneHandler.duty = b'{"code":0,"data":{"loginStatus":"1","loginStatus":"0"}}'
                execute("duty", expected=2)
                conf = root / "report.conf"
                url = f"https://127.0.0.1:{report_server.server_port}/report"
                conf.write_text(f"{url}\n{'F' * 64}\n{cert}\n", encoding="ascii")
                execute("check", str(conf), output=b"204")
                execute("upload", str(conf), input_bytes=b'{"findings":0}', output=b"204")
                conf.write_text(f"{url}\n{'0' * 64}\n{cert}\n", encoding="ascii")
                execute("check", str(conf), output=b"401")
                bad_url = url.replace("127.0.0.1", "localhost")
                conf.write_text(f"{bad_url}\n{'F' * 64}\n{cert}\n", encoding="ascii")
                execute("check", str(conf), expected=2, output=b"0")
                conf.write_text(f"{url}\n{'F' * 64}\n\n", encoding="ascii")
                execute("check", str(conf), expected=2, output=b"0")
            finally:
                for server in servers:
                    server.shutdown()


if __name__ == "__main__":
    main()
