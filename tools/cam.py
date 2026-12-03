#!/usr/bin/env python3
# Envía un comando al shell de la cámara por /dev/ttyACM0 y muestra la salida.
# uso: cam.py 'comando' [segundos_espera]
import os, sys, termios, time, select, tty

dev = os.environ.get("CAMTTY", "/dev/ttyACM0")
cmd = sys.argv[1]
wait = float(sys.argv[2]) if len(sys.argv) > 2 else 3.0
fd = os.open(dev, os.O_RDWR | os.O_NOCTTY)
tty.setraw(fd)
termios.tcflush(fd, termios.TCIOFLUSH)
# descartar salida pendiente de comandos anteriores
t = time.time() + 0.5
while time.time() < t:
    r, _, _ = select.select([fd], [], [], 0.1)
    if r:
        os.read(fd, 65536)
        t = time.time() + 0.3
mark = "__FIN_%d__" % int(time.time())
os.write(fd, (cmd + "; echo " + mark + "\n").encode())
buf = b""
end = time.time() + wait
while time.time() < end:
    r, _, _ = select.select([fd], [], [], 0.2)
    if r:
        buf += os.read(fd, 65536)
        if (mark + "\r\n").encode() in buf or (mark + "\n").encode() in buf:
            break
os.close(fd)
out = buf.decode(errors="replace").replace("\r", "")
lines = out.split("\n")
# quitar eco del comando y marca
lines = [l for l in lines if mark not in l]
print("\n".join(lines).strip())
