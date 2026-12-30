#!/usr/bin/python3
# Asks a QEMU virtual machine's screen for another size, the way a resizable window does: vnc-size.py <socket> <width> <height>
import socket, struct, sys, time
s = socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); w, h = int(sys.argv[2]), int(sys.argv[3])
def get(n):
    b = b''
    while len(b) < n: b += s.recv(n - len(b)) or sys.exit('closed')
    return b
get(12); s.sendall(b'RFB 003.008\n')
get(get(1)[0]); s.sendall(b'\x01'); get(4); s.sendall(b'\x01')
get(20); get(struct.unpack('>I', get(4))[0])
s.sendall(struct.pack('>BxHii', 2, 2, 0, -308))
s.sendall(struct.pack('>BBHHHH', 3, 1, 0, 0, 16, 16))
time.sleep(1)
s.sendall(struct.pack('>BxHHBxIHHHHI', 251, w, h, 1, 0, 0, 0, w, h, 0))
time.sleep(float(sys.argv[4]) if len(sys.argv) > 4 else 3)   # some devices forget the size when the viewer leaves
