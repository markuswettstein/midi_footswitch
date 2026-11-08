#!/usr/bin/env python3
"""Print the footswitch's diagnostic log over USB serial without resetting it.

Usage: readlog.py PORT [c]   (c = clear voltage/temperature peaks first)
"""
import os, select, sys, termios, time

port = sys.argv[1]
fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
attrs = termios.tcgetattr(fd)
attrs[4] = attrs[5] = termios.B115200
attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
attrs[0] = attrs[1] = attrs[3] = 0
termios.tcsetattr(fd, termios.TCSANOW, attrs)

time.sleep(0.5)
try:  # drop anything already buffered
    while os.read(fd, 4096):
        pass
except BlockingIOError:
    pass

cmd = sys.argv[2].encode() if len(sys.argv) > 2 else b"d"
os.write(fd, cmd)  # any character triggers the dump; "c" clears peaks first
out, end = b"", time.time() + 2
while time.time() < end:
    if select.select([fd], [], [], 0.2)[0]:
        try:
            out += os.read(fd, 4096)
        except BlockingIOError:
            pass
print(out.decode(errors="replace") or "no answer (wrong port, or old firmware?)")
