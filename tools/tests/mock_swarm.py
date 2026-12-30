#!/usr/bin/env python3
"""A pretend swarm for run_torrent_swarm_test.sh: trackers (some dead), a DHT (most nodes silent) and people sharing made-up files.

mock_swarm.py DIR   writes DIR/env ("name value" lines) when it is ready. The people have this machine's own network address: the
engine does not connect to 127.x. A file's bytes follow from their place in it, so that the test can check what it reads.
"""
import asyncio, hashlib, math, os, random, socket, struct, sys

BLOCK = 16384
DIR = sys.argv[1]
env = {}


def own_address():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(('192.0.2.1', 9))  # sends nothing
        return s.getsockname()[0]
    except OSError:
        return ''
    finally:
        s.close()


IP = own_address()


def block(i, n=BLOCK):
    return (struct.pack('>Q', (i * 0x9E3779B97F4A7C15 + 1) & (2**64 - 1)) * (BLOCK // 8))[:n]


def message(i, body=b''):
    return struct.pack('>IB', 1 + len(body), i) + body


def compact(peers):
    return b''.join(socket.inet_aton(ip) + struct.pack('>H', port) for ip, port in peers)


class Line:
    """What everybody together can send."""

    def __init__(self, rate):
        self.rate, self.free, self.sent = rate, 0.0, 0


class Film:
    def __init__(self, name, size, piece, line=12.5e6):
        self.name, self.size, self.piece, self.line, self.peers = name, size, piece, Line(line), []
        hashes = b''.join(hashlib.sha1(b''.join(block(i) for i in range(p // BLOCK, (p + piece) // BLOCK))).digest() for p in range(0, size, piece))
        self.pieces = len(hashes) // 20
        self.info = b'd6:lengthi%de4:name8:film.mkv12:piece lengthi%de6:pieces%d:%se' % (size, piece, len(hashes), hashes)
        self.hash = hashlib.sha1(self.info).digest()
        env[name] = self.hash.hex()

    async def add(self, **how):
        server = await asyncio.start_server(lambda r, w: person(self, how, r, w), IP, 0, limit=1 << 20)
        self.peers.append((IP, server.sockets[0].getsockname()[1]))


async def person(film, how, r, w):
    """rate, delay (before the network), rtt, late (before the handshake), list (seconds per part of the file list, None: never),
    stalls (now and then nothing for a while)"""
    rate, rtt, sender = how.get('rate', 1e6), how.get('rtt', 0.03), None
    queue, more = [], asyncio.Event()
    rnd = random.Random(int(rate))

    async def send():
        loop, free, until, speed = asyncio.get_running_loop(), 0.0, 0.0, 1.0
        while True:
            while not queue:
                more.clear()
                await more.wait()
            asked, index, begin, n = queue[0]
            now = loop.time()
            if now < asked + rtt:
                await asyncio.sleep(asked + rtt - now)
                continue
            queue.pop(0)
            if how.get('stalls') and now > until:
                until, speed = now + rnd.uniform(1, 3), 0.03 if rnd.random() < 0.1 else math.exp(rnd.gauss(0, 0.5))
            free = max(free, now) + n / (rate * speed)
            film.line.free = max(film.line.free, now) + n / film.line.rate
            wait = max(free, film.line.free) - now
            if wait > 0.002:
                await asyncio.sleep(wait)
            film.line.sent += n
            w.write(struct.pack('>IBII', 9 + n, 7, index, begin) + block((index * film.piece + begin) // BLOCK, n))

    try:
        await asyncio.sleep(how.get('late', 0))
        hello = await r.readexactly(68)
        if hello[28:48] != film.hash:
            return
        full = bytearray(b'\xff' * ((film.pieces + 7) // 8))
        if film.pieces % 8:
            full[-1] = (0xff << (8 - film.pieces % 8)) & 0xff
        w.write(hello[:20] + b'\0\0\0\0\0\x10\0\0' + film.hash + b'-TEST00-' + os.urandom(12) +
                message(20, b'\0d1:md11:ut_metadatai3ee13:metadata_sizei%dee' % len(film.info)) + message(5, bytes(full)))
        sender = asyncio.create_task(send())
        while True:
            n, = struct.unpack('>I', await r.readexactly(4))
            if not n:
                continue
            m = await r.readexactly(n)
            if m[0] == 2:  # interested
                w.write(message(1))
            elif m[0] == 6:
                queue.append((asyncio.get_running_loop().time(),) + struct.unpack('>III', m[1:13]))
                more.set()
            elif m[0] == 8:
                gone = struct.unpack('>III', m[1:13])
                queue[:] = [q for q in queue if q[1:] != gone]
            elif m[0] == 20 and m[1] == 3 and b'msg_typei0e' in m and how.get('list', 0) is not None:
                k = int(m.split(b'5:piecei')[1].split(b'e')[0])
                await asyncio.sleep(how.get('list', 0))
                w.write(message(20, b'\1d8:msg_typei1e5:piecei%de10:total_sizei%dee' % (k, len(film.info)) + film.info[k * BLOCK:(k + 1) * BLOCK]))
    except (asyncio.IncompleteReadError, ConnectionError, OSError):
        pass
    finally:
        if sender:
            sender.cancel()
        w.close()


# ---- trackers --------------------------------------------------------------------------------

async def web_tracker(films, r, w):
    try:
        head = (await r.readuntil(b'\r\n\r\n')).decode('latin1')
        path = head.split(' ')[1]
        agent = next((x[12:] for x in head.split('\r\n') if x.lower().startswith('user-agent: ')), '')
        if path.startswith('/hang'):
            await asyncio.sleep(60)
        if path.startswith('/sent/'):  # what a film's people have sent so far
            body = str(films[path[6:]].line.sent).encode()
        elif path.startswith('/shy') and (not agent or agent.startswith('Mozilla')):
            w.write(b'HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n')
            return
        else:
            name = path[1:].split('/')[0]
            peers = compact(films[name].peers if name in films else [('192.0.2.%d' % (len(name) + k), 7000) for k in range(3)])
            body = b'd8:intervali1800e5:peers%d:%se' % (len(peers), peers)
        w.write(b'HTTP/1.1 200 OK\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s' % (len(body), body))
        await w.drain()
    except (asyncio.IncompleteReadError, ConnectionError, OSError):
        pass
    finally:
        w.close()


class UdpTracker(asyncio.DatagramProtocol):
    def connection_made(self, transport):
        self.out = transport

    def datagram_received(self, d, who):
        if len(d) >= 98:
            self.out.sendto(struct.pack('>IIIII', 1, struct.unpack('>I', d[12:16])[0], 1800, 0, 2) + compact([('192.0.2.201', 7001), ('192.0.2.202', 7001)]), who)
        elif len(d) >= 16:
            self.out.sendto(struct.pack('>II', 0, struct.unpack('>I', d[12:16])[0]) + b'12345678', who)


class Silent(asyncio.DatagramProtocol):
    pass


# ---- the DHT ---------------------------------------------------------------------------------

def common(a, b):
    """leading bits two numbers share"""
    return 160 - (int.from_bytes(a, 'big') ^ int.from_bytes(b, 'big')).bit_length()


class Node(asyncio.DatagramProtocol):
    everyone, wanted, answer = [], b'', b''

    def __init__(self, number, alive):
        self.id, self.alive = number, alive

    def connection_made(self, transport):
        self.out = transport
        Node.everyone.append((self.id, transport.get_extra_info('sockname')[1]))

    def datagram_received(self, d, who):
        if not self.alive or b'1:y1:q' not in d:
            return
        tid = d.split(b'1:t')[-1]
        n, _, tid = tid.partition(b':')
        tid = tid[:int(n)]
        body = b'2:id20:' + self.id
        for key in (b'9:info_hash20:', b'6:target20:'):
            if key in d:
                target = d.split(key)[1][:20]
                # A node knows its neighbourhood: each step gets a little closer, as in the real one.
                near = [e for e in Node.everyone if common(e[0], target) <= common(self.id, target) + 1 and e[0] != self.id]
                near.sort(key=lambda e: int.from_bytes(e[0], 'big') ^ int.from_bytes(target, 'big'))
                body += b'5:nodes%d:' % (26 * len(near[:8])) + b''.join(i + socket.inet_aton(IP) + struct.pack('>H', p) for i, p in near[:8])
                if key[0:1] == b'9':
                    body += b'5:token4:abcd'
                    if target == Node.wanted and common(self.id, target) >= Node.close:
                        body += b'6:valuesl6:' + Node.answer + b'e'
        self.out.sendto(b'd1:rd' + body + b'e1:t%d:' % len(tid) + tid + b'1:y1:re', who)


async def main():
    if not IP:
        print('no network address of its own', file=sys.stderr)
        sys.exit(3)
    loop = asyncio.get_running_loop()
    rnd = random.Random(7)
    films = {}
    # Its list of parts: the first to answer never sends it, the second does.
    f = films['silent'] = Film('silent', 8 << 20, 1 << 18)
    await f.add(list=None)
    await f.add(late=0.5)
    # One person, large pieces.
    f = films['large'] = Film('large', 64 << 20, 16 << 20)
    await f.add(rate=2e6)
    # Many people of all speeds on a line that is full.
    f = films['many'] = Film('many', 160 << 20, 1 << 18)
    for _ in range(90):
        await f.add(rate=min(3e6, 60e3 * math.exp(rnd.gauss(0, 1.5))), rtt=rnd.uniform(0.03, 0.2), late=min(6, rnd.expovariate(1 / 2)), stalls=True)
    # People who are found through the DHT only.
    f = films['dht'] = Film('dht', 1 << 20, 1 << 18)
    await f.add()
    web = await asyncio.start_server(lambda r, w: web_tracker(films, r, w), '127.0.0.1', 0)
    env['web'] = web.sockets[0].getsockname()[1]
    alive, _ = await loop.create_datagram_endpoint(UdpTracker, local_addr=('127.0.0.1', 0))
    env['udp'] = alive.get_extra_info('sockname')[1]
    for k in range(3):
        dead, _ = await loop.create_datagram_endpoint(Silent, local_addr=('127.0.0.1', 0))
        env['dead%d' % k] = dead.get_extra_info('sockname')[1]
    Node.wanted, Node.answer = f.hash, compact(f.peers)
    first = None
    for k in range(240):
        number = rnd.randbytes(20)
        out, node = await loop.create_datagram_endpoint(lambda n=number, a=k == 0 or rnd.random() < 0.35: Node(n, a), local_addr=(IP, 0))
        first = first or out.get_extra_info('sockname')[1]
    Node.close = sorted((common(i, f.hash) for i, _ in Node.everyone), reverse=True)[7]
    env['node'], env['ip'] = first, IP
    with open(DIR + '/env.new', 'w') as out:
        out.writelines('%s %s\n' % x for x in env.items())
    os.rename(DIR + '/env.new', DIR + '/env')
    await asyncio.sleep(600)


asyncio.run(main())
