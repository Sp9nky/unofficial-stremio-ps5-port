#!/usr/bin/env python3
"""A Usenet provider, an indexer and test releases, for run_usenet_test.sh.

  mock_nntp_server.py DIR NNTP_PORT HTTP_PORT [CERT KEY]

Serves over TLS when a certificate is given. The releases are made here from DIR/video.mkv (any file): the RAR volumes
are written by this script, stored, so no RAR program is needed. NZBs are at http://127.0.0.1:HTTP_PORT/<release>.nzb.
Counters are at /stats.
"""
import hashlib, http.server, json, os, random, socketserver, ssl, struct, subprocess, sys, threading, time, zlib

DIR, NNTP, HTTP = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
CERT = sys.argv[4:6] if len(sys.argv) > 5 else None
USER, PASS, LIMIT = "me@home", "p@ss/w:rd%1", 6
ART = 100_000
articles, releases, gone, damaged_once = {}, {}, set(), set()
mixed_once, mixed_always = {}, {}
stats = {"logins": 0, "refused": 0, "over_limit": 0, "body": 0, "stat": 0, "peak": 0, "open": 0}
lock = threading.Lock()
busy_until = 0
damaged_always = {"damaged-first.0.1&x@test"}
TABLE = [bytes([(i + 42) & 255]) if (i + 42) & 255 not in (0, 10, 13, 61) else b"=" + bytes([(i + 106) & 255]) for i in range(256)]


def yenc(data, name, part, total, begin, size):
    out = [b"=ybegin part=%d total=%d line=128 size=%d name=%s\r\n=ypart begin=%d end=%d\r\n" % (part, total, size, name.encode(), begin + 1, begin + len(data))]
    enc = b"".join(TABLE[b] for b in data)
    i = 0
    while i < len(enc):
        j = min(len(enc), i + 128)
        if enc[j - 1:j] == b"=" and j < len(enc):
            j += 1
        line = enc[i:j]
        out.append((b"." if line[:1] == b"." else b"") + line + b"\r\n")
        i = j
    out.append(b"=yend size=%d part=%d pcrc32=%08x\r\n" % (len(data), part, zlib.crc32(data)))
    return b"".join(out)


def post(release, files, subject=None, art=ART, yname=None, meta=""):
    """files: [(name, bytes)]"""
    xml = ['<?xml version="1.0" encoding="UTF-8"?>\n<!DOCTYPE nzb PUBLIC "-//newzBin//DTD NZB 1.1//EN" "x">\n<nzb xmlns="http://www.newzbin.com/DTD/2003/nzb">\n<head><meta type="title">T &amp; T</meta>%s</head>' % meta]
    for k, (name, data) in enumerate(files):
        total = max(1, -(-len(data) // art))
        s = subject(k, name) if subject else '[%d/%d] - &quot;%s&quot; yEnc (1/%d)' % (k + 1, len(files), name, total)
        xml.append('<file poster="a &lt;b@c&gt;" date="1" subject="%s"><groups><group>a.b.x</group></groups><segments>' % s)
        segs = []
        for i in range(total):
            piece = data[i * art:(i + 1) * art]
            mid = "%s.%d.%d&x@test" % (release, k, i + 1)
            articles[mid] = (piece, yname(k) if yname else name, i + 1, total, i * art, len(data))
            segs.append('<segment bytes="%d" number="%d">%s</segment>' % (len(piece) * 103 // 100, i + 1, mid.replace("&", "&amp;")))
        random.Random(1).shuffle(segs)  # the order in an NZB is not guaranteed
        xml.append("".join(segs) + "</segments></file>")
    xml.append("</nzb>")
    releases[release] = "\n".join(xml).encode()


# ---- RAR writers (stored) ------------------------------------------------------------------------------------------
def b4(kind, flags, body):
    h = struct.pack("<BHH", kind, flags, 7 + len(body)) + body
    return struct.pack("<H", zlib.crc32(h) & 0xFFFF) + h


def aes(key, iv, data):
    data += b"\0" * (-len(data) % 16)
    return subprocess.run(["openssl", "enc", "-aes-%d-cbc" % (len(key) * 8), "-nopad", "-K", key.hex(), "-iv", iv.hex()], input=data, stdout=subprocess.PIPE, check=True).stdout


LONG = "a much longer pässword & more, 45 characters."


def key4(password, salt):
    """RAR 3/4's key and IV, with its habit of writing over long passwords while it hashes them."""
    if password == LONG:  # worked out by the code below, to save time
        return bytes.fromhex("3939ee76614f78f2f66ec4a027ee1977"), bytes.fromhex("249c88aabf6d4cbcd8e9a5d96c62da0a")
    raw, h, n, iv = bytearray(password.encode("utf-16-le") + salt), hashlib.sha1(), 0, b""
    for i in range(0x40000):
        h.update(raw)
        at = 64 - (n & 63)
        while at + 63 < len(raw):
            w = list(struct.unpack(">16I", raw[at:at + 64]))
            for t in range(16, 80):
                x = w[t - 3] ^ w[t - 8] ^ w[t - 14] ^ w[t - 16]
                w.append((x << 1 | x >> 31) & 0xFFFFFFFF)
            raw[at:at + 64] = struct.pack("<16I", *w[64:])
            at += 64
        h.update(struct.pack("<I", i)[:3])
        n += len(raw) + 3
        if i % 0x4000 == 0:
            iv += h.digest()[19:]
    return struct.pack("<4I", *struct.unpack(">4I", h.digest()[:16])), iv


def rar4(files, vol, method=0x30, encrypted=False, password=None, headers=False):
    """Volumes of exactly `vol` bytes (but the last), as RAR makes them."""
    vols, cur, n = [], None, 0
    def begin():
        nonlocal cur
        cur = b"Rar!\x1a\x07\x00" + b4(0x73, 0x0001 | 0x0010 | (0x0100 if not vols else 0), b"\0" * 6)
    def end(more):
        nonlocal cur
        vols.append(cur + b4(0x7B, 0x4000 | 0x0002 | 0x0008 | (1 if more else 0), struct.pack("<IH", 0, len(vols))))
    if password:
        salt = b"saltsalt"
        key, iv = key4(password, salt)
        encrypted = True
    if headers:  # locked too: each with the salt before it
        lock_it = lambda h: salt + aes(key, iv, h)
        def begin():
            nonlocal cur
            cur = b"Rar!\x1a\x07\x00" + b4(0x73, 0x0001 | 0x0010 | 0x80 | (0x0100 if not vols else 0), b"\0" * 6)
        def end(more):
            nonlocal cur
            vols.append(cur + lock_it(b4(0x7B, 0x4000 | 0x0002 | 0x0008 | (1 if more else 0), struct.pack("<IH", 0, len(vols)))))
    begin()
    for name, plain in files:
        pos, nm = 0, name.encode()
        data = aes(key, iv, plain) if password else plain + b"\0" * (-len(plain) % 16 if encrypted else 0)
        while True:
            head = 7 + 25 + len(nm) + 8 + (8 if password else 0) + (40 if headers else 0)
            room = vol - len(cur) - head - 13
            if room <= 0:
                end(True); begin(); continue
            piece = data[pos:pos + room]
            before, after = pos > 0, pos + len(piece) < len(data)
            fl = 0x8000 | 0x100 | (1 if before else 0) | (2 if after else 0) | (4 if encrypted else 0) | (0x400 if password else 0)
            body = struct.pack("<IIBIIBBHI", len(piece), len(plain) & 0xFFFFFFFF, 3, zlib.crc32(piece if after else plain), 0, 29, method, len(nm), 32) + struct.pack("<II", 0, len(plain) >> 32) + nm + (salt if password else b"")
            h = b4(0x74, fl, body)
            cur += (lock_it(h) if headers else h) + piece
            pos += len(piece)
            if pos >= len(data):
                break
            end(True); begin()
    end(False)
    return vols


def vint(v):
    out = b""
    while True:
        b = v & 127
        v >>= 7
        out += bytes([b | (128 if v else 0)])
        if not v:
            return out


def b5(kind, flags, body, data=None, extra=b""):
    if extra: flags |= 1
    h = vint(kind) + vint(flags) + (vint(len(extra)) if extra else b"") + (vint(data) if data is not None else b"") + body + extra
    h = vint(len(h)) + h
    return struct.pack("<I", zlib.crc32(h)) + h


def rar5(files, vol, method=0, vary=False, encrypted=False):
    vols, cur = [], None
    rng = random.Random(5)
    def begin():
        nonlocal cur
        cur = b"Rar!\x1a\x07\x01\x00" + b5(1, 0, vint(1 | (2 if vols else 0)) + (vint(len(vols)) if vols else b""))
        if not vols:
            cur += b5(3, 2, vint(0) + vint(5) + vint(0) + vint(0) + vint(0) + vint(3) + b"CMT", data=5) + b"hello"
    def end(more):
        vols.append(cur + b5(5, 0, vint(1 if more else 0)))
    begin()
    for name, plain in files:
        pos, nm = 0, name.encode()
        data = plain + b"\0" * (-len(plain) % 16 if encrypted else 0)
        extra = (lambda r: vint(len(r)) + r)(vint(1) + b"\0" * 30) if encrypted else b""
        while True:
            size = vol + (rng.randrange(0, 5000) if vary else 0)
            left = len(data) - pos
            def head(n, after):
                fl = 2 | (8 if pos else 0) | (16 if after else 0)
                return b5(2, fl, vint(4) + vint(len(plain)) + vint(32) + struct.pack("<I", zlib.crc32(data[pos:pos + n] if after else plain)) + vint(method << 7) + vint(1) + vint(len(nm)) + nm, data=n, extra=extra)
            room = size - len(cur) - 8
            n = min(left, room - len(head(room, True)))
            if n <= 0:
                end(True); begin(); continue
            cur += head(n, n < left) + data[pos:pos + n]
            pos += n
            if pos >= len(data):
                break
            end(True); begin()
    end(False)
    return vols


def build():
    v = open(os.path.join(DIR, "video.mkv"), "rb").read()
    small = v[: len(v) // 3]
    hexname = lambda k: "%032x" % (k * 7919 + 12345678901234567890)
    obf = lambda k, n: hexname(k)
    nfo = ("a.nfo", b"hi" * 100)
    junk = [("Film.par2", b"p" * 5000), ("Film.vol0+1.par2", b"p" * 250000), ("Film.nfo", b"n" * 900)]
    old = lambda b: lambda i: b + (".rar" if i == 0 else ".r%02d" % (i - 1) if i <= 100 else ".s%02d" % (i - 101))
    new = lambda b, w=2: lambda i: "%s.part%0*d.rar" % (b, w, i + 1)
    named = lambda vols, f: [(f(i), d) for i, d in enumerate(vols)]
    post("plain", [("Film.2020.sample.mkv", small[:90000]), ("Film.2020.mkv", v)] + junk)
    post("plain-odd", [("Film.2020.mkv", v)], art=71_234)
    post("plain-big", [("Film.2020.mkv", v)], art=4_000_000)
    post("dead-names", [("Film", v)], subject=obf)
    post("split", [("Film.mkv.%03d" % (i + 1), v[i * 1_000_003:(i + 1) * 1_000_003]) for i in range(-(-len(v) // 1_000_003))] + junk)
    post("rar4", junk + named(rar4([nfo, ("Film.2020.mkv", v)], 500_000), old("Film.2020")))
    r5 = rar5([nfo, ("Film.2020.mkv", v)], 50_000)   # over 128 volumes: the headers change size on the way
    assert len(r5) > 200, len(r5)
    post("rar5", named(r5, new("Film.2020", 3)) + junk)
    post("rar5-vary", named(rar5([("Film.2020.mkv", v)], 300_000, vary=True), new("Film.2020")))
    post("rar-single", [("Film.rar", rar5([("Film.2020.mkv", v)], 1 << 40)[0])])
    post("rar-obfuscated", [(hexname(i), d) for i, d in sorted(enumerate(rar5([("q8w7e6.mkv", v)], 400_000)), key=lambda x: hexname(x[0])[::-1])], subject=lambda k, n: n)
    post("rar4-obfuscated", [(hexname(i), d) for i, d in enumerate(rar4([("abc.mkv", v)], 400_000))], subject=lambda k, n: "[%d] %s" % (k, n))
    post("yenc-names", named(rar4([("Film.2020.mkv", v)], 400_000), old("Film.2020")), subject=obf)
    post("plain-obfuscated", [("x", v), ("y", b"z" * 400_000)], subject=obf, yname=hexname)
    pack = [("Show.S01E01.mkv", v[::-1]), ("Show.S01E02.mkv", v), ("Show.S01E03.mkv", small)]
    post("pack", pack)
    post("pack-rar", named(rar5(pack, 350_000), new("Show.S01")))
    post("pack-rars", [x for n, d in pack for x in named(rar4([(n, d)], 350_000), old(n[:-4]))])
    post("compressed", named(rar5([("Film.mkv", v)], 400_000, method=3), new("Film")))
    post("encrypted", named(rar5([("Film.mkv", v)], 400_000, encrypted=True), new("Film")))
    post("encrypted4", named(rar4([("Film.mkv", v)], 400_000, encrypted=True), old("Film")))
    pw = lambda *p: "".join('<meta type="password">%s</meta>' % x.replace("&", "&amp;") for x in p)
    long_one = LONG
    locked = {
        "locked4": (rar4([nfo, ("Film.2020.mkv", v)], 400_001, password="s3cret&"), "s3cret&"),
        "locked4-long": (rar4([("Film.2020.mkv", v)], 400_000, password=long_one), long_one),
        "locked4-names": (rar4([nfo, ("Film.2020.mkv", v)], 400_000, password=long_one, headers=True), long_one),
    }
    for n, (vols, p) in locked.items():
        post(n, named(vols, old("Film")), meta=pw(p))
    post("locked4-second", named(locked["locked4"][0], old("Film")), meta=pw("wrong", "s3cret&"))
    post("locked4-in-name", named(locked["locked4"][0], old("Film")), meta='<meta type="name">Film{{s3cret&amp;}}</meta>')
    post("locked4-wrong", named(locked["locked4"][0], old("Film")), meta=pw("wrong"))
    post("locked4-names-wrong", named(locked["locked4-names"][0], old("Film")), meta=pw("wrong"))
    post("locked4-names-none", named(locked["locked4-names"][0], old("Film")))
    post("seven", [("Film.7z.001", b"7z\xbc\xaf\x27\x1c" + v)])
    post("lost-volume", [x for i, x in enumerate(named(rar4([("Film.mkv", v)], 400_000), old("Film"))) if i != 5])
    post("lost-end", named(rar5([("Film.mkv", v)], 400_000), new("Film"))[:-3])
    if os.path.isdir(os.path.join(DIR, "real")):  # made by the real RAR (run_usenet_test.sh)
        d = os.path.join(DIR, "real")
        real = lambda d: [(n, open(os.path.join(d, n), "rb").read()) for n in sorted(os.listdir(d))]
        post("real-rar", real(d))
        for kind in ("p", "hp"):
            files = real(os.path.join(DIR, "real-" + kind))
            post("real-" + kind, files, meta=pw("no", "real pässword"))
            post("real-%s-wrong" % kind, files, meta=pw("no"))
            post("real-%s-none" % kind, files)
            post("real-%s-obfuscated" % kind, [(hexname(i), x) for i, (n, x) in sorted(enumerate(files), key=lambda x: hexname(x[0])[::-1])], subject=lambda k, n: n, meta=pw("real pässword"))
    if os.environ.get("DUMP"):  # so that unrar can check the archives this script writes
        for r, vols in (("r4", named(rar4([nfo, ("Film.2020.mkv", v)], 500_000), old("Film"))), ("r5", named(r5, new("Film", 3))), *((n, named(x[0], old("Film"))) for n, x in locked.items())):
            os.makedirs(os.path.join(DIR, r))
            for n, data in vols:
                open(os.path.join(DIR, r, n), "wb").write(data)
    for r in ("dead", "holes", "half", "damaged", "mixed-up", "misplaced"):
        post(r, [("Film.mkv", v)])
    mine = lambda r: sorted((m for m in articles if m.startswith(r + ".")), key=lambda m: articles[m][4])
    gone.update(mine("dead") + mine("dead-names"))
    gone.update(mine("holes")[k] for k in (30, 31, 50))
    gone.update(mine("half")[20:])
    damaged_once.update(mine("damaged")[k] for k in (0, 5, 40))
    m = mine("mixed-up")   # the first time another article comes: with its own id, or under the id asked for
    mixed_once.update({m[k]: (m[k + 3], k % 2) for k in range(0, len(m) - 3, 4)})
    m = mine("misplaced")  # always another one
    mixed_always.update({m[k]: m[k - 20] for k in (30, 45)})
    post("damaged-first", named(rar4([("Film.2020.mkv", v)], 500_000), old("Film.2020")))
    releases["password"] = releases["plain"].replace(b"<head>", b'<head><meta type="password">x</meta>')


class Nntp(socketserver.StreamRequestHandler):
    everything = False
    mine = 0  # open connections of this provider

    def setup(self):
        if CERT and not self.everything:
            self.request = CTX.wrap_socket(self.request, server_side=True)
        super().setup()

    def handle(self):
        say = lambda s: (self.wfile.write(s.encode() + b"\r\n"), self.wfile.flush())
        user, ok, served = "", False, 0
        with lock:
            stats["open"] += 1
            type(self).mine += 1
            stats["peak"] = max(stats["peak"], stats["open"])
        try:
            say("200 hello")
            while True:
                line = self.rfile.readline()
                if not line:
                    return
                line = line.decode("latin1").rstrip("\r\n")
                cmd = line.split(" ")[0].upper()
                if line.startswith("AUTHINFO USER "):
                    user = line[14:]
                    say("381 more")
                elif line.startswith("AUTHINFO PASS "):
                    if user != USER or line[14:] != PASS:
                        stats["refused"] += 1
                        say("481 wrong")
                        return
                    if type(self).mine > LIMIT or time.time() < busy_until:
                        stats["over_limit"] += 1
                        say("502 Too many connections")
                        return
                    ok = True
                    stats["logins"] += 1
                    say("281 ok")
                elif not ok:
                    say("480 sign in")
                elif cmd in ("BODY", "STAT"):
                    stats[cmd.lower()] += 1
                    mid = line.split("<")[1][:-1]
                    if mid not in articles or (mid in gone and not self.everything):
                        say("430 no such article")
                        continue
                    if cmd == "STAT":
                        say("223 0 <%s>" % mid)
                        continue
                    served += 1
                    if served % 45 == 0:   # a connection that drops in the middle of an article
                        self.wfile.write(b"222 0\r\n=ybegin part=1 li")
                        return
                    said = mid
                    if mid in mixed_once:
                        mid, honest = mixed_once.pop(mid)
                        said = mid if honest else said
                    mid = mixed_always.get(mid, mid)
                    piece, name, part, total, begin, size = articles[mid]
                    data = yenc(piece, name, part, total, begin, size)
                    if mid in damaged_once or mid in damaged_always:
                        damaged_once.discard(mid)
                        data = data[:5000] + b"xxxx" + data[5004:]
                    time.sleep(0.005)
                    self.wfile.write(b"222 0 <%s>\r\n" % said.encode() + data + b".\r\n")
                    self.wfile.flush()
                elif cmd == "QUIT":
                    say("205 bye")
                    return
                else:
                    say("500 what")
        except (OSError, ssl.SSLError):
            pass
        finally:
            with lock:
                stats["open"] -= 1
                type(self).mine -= 1


class Web(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        global busy_until
        name = self.path.strip("/").replace(".nzb", "")
        if name == "busy":  # every connection is taken for a while
            busy_until, name = time.time() + 5, "plain"
        body, code = releases.get(name), 200
        if name == "stats":
            body = json.dumps(stats).encode()
        elif name == "limit":
            body = b'<?xml version="1.0"?><error code="500" description="Request limit reached"/>'
        elif body is None:
            body, code = b"no", 404
        self.send_response(code)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *a):
        pass


class Server(socketserver.ThreadingTCPServer):
    allow_reuse_address = daemon_threads = True

    def handle_error(self, *a):
        pass


if CERT:
    CTX = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    CTX.load_cert_chain(*CERT)
build()


class Backup(Nntp):  # a second provider, not encrypted, that has everything
    everything = True
    mine = 0


threading.Thread(target=Server(("127.0.0.1", NNTP + 1), Backup).serve_forever, daemon=True).start()
threading.Thread(target=Server(("127.0.0.1", NNTP), Nntp).serve_forever, daemon=True).start()


class WebServer(http.server.ThreadingHTTPServer):
    def server_bind(self):  # HTTPServer's own looks its host name up, which can take many seconds
        socketserver.TCPServer.server_bind(self)
        self.server_name, self.server_port = self.server_address


web = WebServer(("127.0.0.1", HTTP), Web)
print("ready", flush=True)
web.serve_forever()
