#!/usr/bin/env python3
# A home router for pppoe.sh: DHCP and a DNS forwarder on one interface, with a
# quirk seen on a real one: an A query for a name in BROKEN is answered with a
# referral (no error, no answer, the zone's NS records, "recursion available").
#   router.py IFACE ADDRESS CLIENT UPSTREAM [EXTRA_DNS]
import socket, struct, sys, threading
iface, addr, client, upstream = sys.argv[1:5]
dns = [addr] + sys.argv[5:6]
BROKEN = {'google.com'}

def dhcp():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    s.setsockopt(socket.SOL_SOCKET, 25, iface.encode() + b'\0')   # SO_BINDTODEVICE
    s.bind(('', 67))
    while True:
        m, _ = s.recvfrom(2048)
        if len(m) < 241 or m[0] != 1:
            continue
        kind, o = 0, m[240:]
        while o and o[0] != 255:
            if o[0] == 0:
                o = o[1:]; continue
            if o[0] == 53:
                kind = o[2]
            o = o[2 + o[1]:]
        ip = socket.inet_aton
        r = bytearray(m[:236]); r[0] = 2
        r[16:20] = ip(client); r[20:24] = ip(addr)
        opt = bytes([53, 1, 2 if kind == 1 else 5, 54, 4]) + ip(addr) + bytes([51, 4]) + struct.pack('>I', 86400)
        opt += bytes([1, 4]) + ip('255.255.255.0') + bytes([3, 4]) + ip(addr)
        opt += bytes([6, 4 * len(dns)]) + b''.join(ip(d) for d in dns) + b'\xff'
        s.sendto(bytes(r) + b'\x63\x82\x53\x63' + opt, ('255.255.255.255', 68))

def name_of(m):
    p, out = 12, []
    while m[p]:
        out.append(m[p + 1:p + 1 + m[p]].decode().lower()); p += 1 + m[p]
    return '.'.join(out), p + 1

def answer(s, m, who):
    try:
        name, end = name_of(m)
        qtype = struct.unpack('>H', m[end:end + 2])[0]
        if name in BROKEN and qtype == 1:
            ns = b''
            for i in range(1, 5):
                t = b'\x03ns%d\xc0\x0c' % i
                ns += b'\xc0\x0c' + struct.pack('>HHIH', 2, 1, 172800, len(t)) + t
            s.sendto(m[:2] + struct.pack('>HHHHH', 0x8180, 1, 0, 4, 0) + m[12:end + 4] + ns, who)
            return
        u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); u.settimeout(4)
        u.sendto(m, (upstream, 53)); s.sendto(u.recv(4096), who)
    except Exception as e:
        print('dns:', e, flush=True)

threading.Thread(target=dhcp, daemon=True).start()
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind((addr, 53))
while True:
    m, who = s.recvfrom(2048)
    threading.Thread(target=answer, args=(s, m, who), daemon=True).start()
