# SPDX-License-Identifier: GPL-2.0-or-later
"""A fake WebDAV server for the archive tests: files in memory; PUT
(plain, or partial with Content-Range when dialect "content-range";
dialect "none" answers a partial PUT 501), MKCOL, HEAD, GET, DELETE; Basic auth; switches: drop the connection once the stored file
reaches drop_at bytes, stall stall_s seconds there instead, force a
status on the next write, answer early_status to the next PUT before
its body is read (then drain it and close), Connection: close on every
answer (close_each); If-None-Match: * on a PUT over an existing file: 412;
HEAD answers the file's size as Content-Length; GET with Range
(bytes=a-b) answers 206 with the range; HTTPS with a cert/key pair.
Dialect "tus" (decision 18, as oCIS/OpenCloud): a Content-Range PUT is
refused (501); OPTIONS answers Tus-Resumable 1.0.0 and Tus-Extension
creation,creation-with-upload,checksum,expiration (no defer-length); a
POST to a collection with Upload-Length and Upload-Metadata filename
creates an upload at <origin>/data/<n> (outside the WebDAV path; 409
when the name exists); PATCH appends at Upload-Offset (409 at another);
HEAD of the upload answers Upload-Offset; the file appears whole at its
name with its last byte."""
import base64
import urllib.parse
import socket
import ssl
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


class Dav:
    def __init__(self, dialect="content-range", auth=None, cert=None):
        self.dialect = dialect
        self.auth = ("Basic " + base64.b64encode(
            ("%s:%s" % auth).encode()).decode()) if auth else None
        self.files = {}
        self.folders = {"/dav"}
        self.drop_at = 0
        self.stall_s = 0
        self.force_status = 0
        self.early_status = 0
        self.close_each = False
        self.requests = []
        # tus: upload path -> [name, length, bytes]
        self.uploads = {}
        dav = self

        class Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def log_message(self, *a):
                pass

            def answer(self, code, body=b""):
                self.send_response(code)
                self.send_header("Content-Length", str(len(body)))
                if dav.close_each:
                    self.send_header("Connection", "close")
                    self.close_connection = True
                self.end_headers()
                self.wfile.write(body)

            def authorised(self):
                if dav.auth and self.headers.get("Authorization") != dav.auth:
                    # chunked error body: covers sc_webdav's chunked path
                    self.send_response(401)
                    self.send_header("Transfer-Encoding", "chunked")
                    self.end_headers()
                    self.wfile.write(b"5\r\nnope!\r\n0\r\n\r\n")
                    return False
                return True

            def tus_answer(self, code, **headers):
                self.send_response(code)
                self.send_header("Content-Length", "0")
                self.send_header("Tus-Resumable", "1.0.0")
                for k, v in headers.items():
                    self.send_header(k.replace("_", "-"), str(v))
                if dav.close_each:
                    self.send_header("Connection", "close")
                    self.close_connection = True
                self.end_headers()

            def do_OPTIONS(self):
                dav.requests.append(("OPTIONS", self.path))
                if not self.authorised():
                    return
                if dav.dialect != "tus":
                    return self.answer(405)
                self.tus_answer(
                    204, Tus_Version="1.0.0",
                    Tus_Extension="creation,creation-with-upload,checksum,"
                    "expiration", Tus_Checksum_Algorithm="md5,sha1,crc32")

            def do_POST(self):
                dav.requests.append(("POST", self.path))
                if not self.authorised():
                    return
                n = int(self.headers.get("Content-Length", "0"))
                self.rfile.read(n)
                length = self.headers.get("Upload-Length")
                meta = self.headers.get("Upload-Metadata", "")
                if (dav.dialect != "tus" or not self.path.endswith("/") or
                        length is None or not meta.startswith("filename ")):
                    return self.answer(400)
                name = base64.b64decode(meta[9:].split(",")[0]).decode()
                path = self.path + urllib.parse.quote(name, safe="-._~")
                if path in dav.files:
                    return self.answer(409)
                up = "/data/%d" % (len(dav.uploads) + 1)
                dav.uploads[up] = [path, int(length), bytearray()]
                host = self.headers.get("Host")
                scheme = "https" if cert else "http"
                self.tus_answer(201, Location="%s://%s%s" % (scheme, host, up))

            def do_PATCH(self):
                dav.requests.append(("PATCH", self.path))
                if not self.authorised():
                    return
                n = int(self.headers.get("Content-Length", "0"))
                u = dav.uploads.get(self.path)
                at = int(self.headers.get("Upload-Offset", "-1"))
                kind = self.headers.get("Content-Type")
                if (u is None or at != len(u[2]) or
                        kind != "application/offset+octet-stream"):
                    self.rfile.read(n)
                    return self.answer(409 if u else 404)
                got = 0
                while got < n:
                    chunk = self.rfile.read(min(65536, n - got))
                    if not chunk:
                        return
                    u[2].extend(chunk)
                    got += len(chunk)
                if len(u[2]) == u[1]:
                    dav.files[u[0]] = bytearray(u[2])
                self.tus_answer(204, Upload_Offset=len(u[2]))

            def do_HEAD(self):
                dav.requests.append(("HEAD", self.path))
                if not self.authorised():
                    return
                u = dav.uploads.get(self.path)
                if u is not None:
                    return self.tus_answer(200, Upload_Offset=len(u[2]),
                                           Upload_Length=u[1],
                                           Cache_Control="no-store")
                f = dav.files.get(self.path)
                if f is None:
                    return self.answer(404)
                self.send_response(200)
                self.send_header("Content-Length", str(len(f)))
                if dav.close_each:
                    self.send_header("Connection", "close")
                    self.close_connection = True
                self.end_headers()

            def do_GET(self):
                dav.requests.append(("GET", self.path))
                if not self.authorised():
                    return
                f = dav.files.get(self.path)
                if f is None:
                    return self.answer(404)
                r = self.headers.get("Range", "")
                if r.startswith("bytes=") and "-" in r:
                    a, b = r[6:].split("-", 1)
                    a, b = int(a), min(int(b), len(f) - 1)
                    if a < len(f):
                        self.send_response(206)
                        body = bytes(f[a:b + 1])
                        self.send_header("Content-Length", str(len(body)))
                        if dav.close_each:
                            self.send_header("Connection", "close")
                            self.close_connection = True
                        self.end_headers()
                        return self.wfile.write(body)
                self.answer(200, bytes(f))

            def do_DELETE(self):
                dav.requests.append(("DELETE", self.path))
                if self.authorised():
                    self.answer(204 if dav.files.pop(self.path, None)
                                is not None else 404)

            def do_MKCOL(self):
                dav.requests.append(("MKCOL", self.path))
                if not self.authorised():
                    return
                if self.path in dav.folders:
                    return self.answer(405)
                dav.folders.add(self.path)
                self.answer(201)

            def write(self, start):
                n = int(self.headers.get("Content-Length", "0"))
                f = dav.files.setdefault(self.path, bytearray())
                if start is None:
                    f[:] = b""
                    start = 0
                got = 0
                while got < n:
                    chunk = self.rfile.read(min(65536, n - got))
                    if not chunk:
                        return False
                    end = start + got + len(chunk)
                    if len(f) < end:
                        f.extend(b"\0" * (end - len(f)))
                    f[start + got:end] = chunk
                    got += len(chunk)
                    if dav.drop_at and len(f) >= dav.drop_at:
                        dav.drop_at = 0
                        if dav.stall_s:
                            time.sleep(dav.stall_s)
                        self.connection.shutdown(socket.SHUT_RDWR)
                        return False
                return True

            def range_start(self, header, prefix):
                v = self.headers.get(header)
                if v is None or not v.startswith(prefix):
                    return None
                return int(v[len(prefix):].split("-")[0])

            def do_PUT(self):
                dav.requests.append(("PUT", self.path))
                if not self.authorised():
                    return
                if dav.early_status:
                    # the answer before the body is read; then the body
                    # drained (a lingering close: the answer is not lost
                    # to a reset) and the connection closed
                    code, dav.early_status = dav.early_status, 0
                    self.send_response(code)
                    self.send_header("Content-Length", "0")
                    self.send_header("Connection", "close")
                    self.end_headers()
                    self.wfile.flush()
                    self.close_connection = True
                    self.rfile.read(int(self.headers.get("Content-Length",
                                                         "0")))
                    return
                if dav.force_status:
                    code, dav.force_status = dav.force_status, 0
                    self.rfile.read(int(self.headers.get("Content-Length",
                                                         "0")))
                    return self.answer(code)
                start = self.range_start("Content-Range", "bytes ")
                if start is not None and dav.dialect != "content-range":
                    self.rfile.read(int(self.headers["Content-Length"]))
                    return self.answer(501)
                existed = self.path in dav.files
                if (start is None and existed and
                        self.headers.get("If-None-Match") == "*"):
                    self.rfile.read(int(self.headers["Content-Length"]))
                    return self.answer(412)
                if self.write(start):
                    self.answer(204 if existed else 201)

        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        if cert:
            ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            ctx.load_cert_chain(*cert)
            self.server.socket = ctx.wrap_socket(self.server.socket,
                                                 server_side=True)
        self.port = self.server.server_address[1]
        self.url = "%s://127.0.0.1:%d/dav" % ("https" if cert else "http",
                                              self.port)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def close(self):
        self.server.shutdown()
        self.server.server_close()
