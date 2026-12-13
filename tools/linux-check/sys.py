# epoll, eventfd, descriptors over a socket pair, a growing buffer (mremap).
import os, select, socket
r, w = os.pipe()
ep = select.epoll()
ep.register(r, select.EPOLLIN)
os.write(w, b"x")
print("epoll", ep.poll(1) == [(r, select.EPOLLIN)])
efd = os.eventfd(3)
print("eventfd", os.eventfd_read(efd) == 3)
a, b = socket.socketpair()
rr, ww = os.pipe()
socket.send_fds(a, [b"hi"], [rr])
msg, fds, _, _ = socket.recv_fds(b, 10, 1)
os.write(ww, b"passed")
print("fdpass", msg == b"hi" and os.read(fds[0], 6) == b"passed")
buf = bytearray()
for _ in range(200):
    buf.extend(b"y" * 100000)
print("grow", len(buf) == 20000000)
import selectors
s = selectors.DefaultSelector()
print("selector", type(s).__name__)
