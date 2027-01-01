# SPDX-License-Identifier: GPL-2.0-or-later
import http.server
import json
import ssl
import subprocess
import sys
import threading
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import focus_box  # noqa: E402

TASKS = {"tasks": []}
REQUESTS = 5


class CountingHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def setup(self):
        super().setup()
        self.server.connections += 1

    def do_GET(self):
        body = json.dumps(TASKS).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        if self.server.closes_after_each_reply:
            self.send_header("Connection", "close")
            self.close_connection = True
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


def start_https_server(tmp_path, closes_after_each_reply):
    key, certificate = tmp_path / "key.pem", tmp_path / "certificate.pem"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt",
                    "ec_paramgen_curve:prime256v1", "-nodes", "-keyout",
                    str(key), "-out", str(certificate), "-days", "1",
                    "-subj", "/CN=localhost"], check=True, capture_output=True)
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), CountingHandler)
    server.connections = 0
    server.closes_after_each_reply = closes_after_each_reply
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(str(certificate), str(key))
    server.socket = context.wrap_socket(server.socket, server_side=True)
    threading.Thread(target=server.serve_forever, args=(0.01,),
                     daemon=True).start()
    return server


@pytest.fixture
def keeping_server(tmp_path):
    server = start_https_server(tmp_path, closes_after_each_reply=False)
    yield server
    server.shutdown()
    server.server_close()


@pytest.fixture
def closing_server(tmp_path):
    server = start_https_server(tmp_path, closes_after_each_reply=True)
    yield server
    server.shutdown()
    server.server_close()


def box_for(server):
    return focus_box.Box("https://127.0.0.1:%d" % server.server_address[1])


def test_requests_share_one_tls_connection(keeping_server):
    box = box_for(keeping_server)
    for _ in range(REQUESTS):
        assert box.req("GET", "/api/tasks") == (200, TASKS)
    assert keeping_server.connections == 1


def test_a_connection_the_server_closed_is_opened_again(closing_server):
    box = box_for(closing_server)
    for _ in range(REQUESTS):
        assert box.req("GET", "/api/tasks") == (200, TASKS)
    assert closing_server.connections == REQUESTS
