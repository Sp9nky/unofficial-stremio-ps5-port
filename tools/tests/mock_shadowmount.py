#!/usr/bin/env python3
"""A stand-in for ShadowMountPlus' API: mock_shadowmount.py <port> <folder> <works|slow|busy|lost|image|stuck|stuck2|reopened>"""
import json, os, socket, struct, sys, threading
from http.server import BaseHTTPRequestHandler, HTTPServer
port, root, mode = int(sys.argv[1]), sys.argv[2], sys.argv[3]
app, store = root + "/homebrew/PPSA77711", root + "/download/PPSA77711"
os.makedirs(app); os.makedirs(store)
open(app + "/eboot.bin", "w").write("app")
open(store + "/download0.dat", "w").write("x" * 5000)
state = {"installed": True, "refused": 0, "scans": 0, "stuck": mode.startswith("stuck"), "mounted": 6 if mode == "works" else 0}


def console():
    """The socket the console reports starts on."""
    s = socket.socket(socket.AF_UNIX)
    s.bind(root + "/console.sock")
    s.listen()
    while True:
        c, _ = s.accept()
        magic, version, what, title = struct.unpack("<IHH32s", c.recv(40))
        good = (magic, version, what, title.rstrip(b"\0")) == (0x534D5343, 1, 2, b"PPSA77711")
        state["stuck"] = state["stuck"] and not good
        c.sendall(struct.pack("<i", 0 if good else 100))
        c.close()


threading.Thread(target=console, daemon=True).start()


class Api(BaseHTTPRequestHandler):
    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        route, answer = self.path.rsplit("/v1/", 1)[1], {"status": 0}
        if route == "games/info":
            state["mounted"] -= 1  # for a while after the app has closed
            answer.update(path=app, title_id=body["title_id"], installed=state["installed"], can_uninstall=True, source_available=True,
                          source_type="image" if mode == "image" else "folder", backport_path="", mounted=state["mounted"] > 0)
        elif route == "games/uninstall":
            state["refused"] += 1
            if state["stuck"]:
                answer = {"status": 16, "error_reason": "runtime_busy"}
            elif mode == "busy" or state["refused"] < 4:  # the app is still being put away
                answer = {"status": 16, "error": "busy", "error_reason": "runtime_busy"}
            else:
                state["installed"] = False
                os.remove(store + "/download0.dat")
        elif route == "scan":
            # A real console with the app open and nothing wrong gave "".
            answer["scan_deferred_reason"] = "runtime_prepared" if state["stuck"] else ""
            if not state["installed"]:
                state["scans"] += 1
            # slow: another game keeps it from scanning for a while
            if not state["installed"] and state["scans"] > {"works": 1, "stuck": 1, "stuck2": 1, "slow": 60}.get(mode, 1e9):
                state["installed"] = True
                open(store + "/download0.dat", "w").write("x" * 100)
        text = json.dumps(answer, indent=1).encode()
        self.send_response(200); self.send_header("Content-Length", str(len(text))); self.end_headers(); self.wfile.write(text)

    def log_message(self, *a):
        pass


HTTPServer(("127.0.0.1", port), Api).serve_forever()
