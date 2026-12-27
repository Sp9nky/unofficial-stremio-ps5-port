#!/usr/bin/env python3
"""A folder over HTTP with Range requests, which http.server does not do: serve_ranges.py PORT DIR"""
import http.server, os, re, sys

os.chdir(sys.argv[2])


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_GET(self):
        try:
            data = open(os.path.basename(self.path), "rb").read()
        except OSError:
            return self.send_error(404)
        m = re.match(r"bytes=(\d+)-(\d*)", self.headers.get("Range", ""))
        a, b = (int(m[1]), min(int(m[2] or len(data)), len(data) - 1)) if m else (0, len(data) - 1)
        self.send_response(206 if m else 200)
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Length", str(b - a + 1))
        if m:
            self.send_header("Content-Range", f"bytes {a}-{b}/{len(data)}")
        self.end_headers()
        try:
            self.wfile.write(data[a:b + 1])
        except OSError:
            pass

    do_HEAD = do_GET

    def log_message(self, *_):
        pass


http.server.ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1])), Handler).serve_forever()
