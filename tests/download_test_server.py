"""A server that misbehaves, for download_test.sh. Usage: <certificate> <key> <file for the two ports>.

Writes "<HTTPS port> <HTTP port>" to the file. Requests without HTTPS are also written to <file>.plain.
"""
import http.server
import ssl
import sys
import threading
import time


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        if self.server is plain:
            with open(sys.argv[3] + ".plain", "a") as log:
                log.write(self.requestline + "\n")
        target = {"/redirect": f"https://localhost:{tls.server_port}/good", "/loop": "/loop",
                  "/downgrade": f"http://localhost:{plain.server_port}/good",
                  "/local": "file:///C:/windows/win.ini"}.get(self.path)
        if target:
            self.send_response(302)
            self.send_header("Location", target)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        self.send_response({"/good": 200, "/endless": 200, "/slow": 200, "/error": 500}.get(self.path, 404))
        if self.path in ("/good", "/error"):
            self.send_header("Content-Length", "5")
        self.end_headers()
        try:
            if self.path in ("/good", "/error"):
                self.wfile.write(b"good\n")
            while self.path == "/endless":
                self.wfile.write(b"x" * 65536)
            while self.path == "/slow":
                self.wfile.write(b"x")
                time.sleep(0.5)
        except OSError:
            pass  # the mod hung up, as it should

    def log_message(self, *_):
        pass


tls = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
plain = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
context.load_cert_chain(sys.argv[1], sys.argv[2])
tls.socket = context.wrap_socket(tls.socket, server_side=True, do_handshake_on_connect=False)
threading.Thread(target=plain.serve_forever, daemon=True).start()
with open(sys.argv[3], "w") as ports:
    ports.write(f"{tls.server_port} {plain.server_port}\n")
tls.serve_forever()
