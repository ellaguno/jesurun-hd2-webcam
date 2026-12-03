#!/usr/bin/env python3
# Descarga la salida binaria de un comando de la cámara (vía base64) a un archivo local.
# uso: camget.py 'comando que escribe binario a stdout' archivo_local [timeout]
import os, sys, termios, time, select, tty, base64

dev = os.environ.get("CAMTTY", "/dev/ttyACM0")
cmd, dst = sys.argv[1], sys.argv[2]
timeout = float(sys.argv[3]) if len(sys.argv) > 3 else 120
fd = os.open(dev, os.O_RDWR | os.O_NOCTTY)
tty.setraw(fd)
termios.tcflush(fd, termios.TCIOFLUSH)
a, b = "__INI_%d__" % os.getpid(), "__FIN_%d__" % os.getpid()
os.write(fd, ("echo %s; (%s) | base64; echo %s\n" % (a, cmd, b)).encode())
buf = b""
end = time.time() + timeout
while time.time() < end:
    r, _, _ = select.select([fd], [], [], 0.2)
    if r:
        buf += os.read(fd, 1 << 20)
        if b.encode() in buf:
            break
os.close(fd)
txt = buf.decode(errors="replace").replace("\r", "")
body = txt.split(a, 1)[1].split(b, 1)[0]
data = base64.b64decode("".join(body.split()))
open(dst, "wb").write(data)
print(dst, len(data), "bytes")
