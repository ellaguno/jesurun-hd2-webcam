#!/usr/bin/env python3
# Sube un archivo a la cámara por /dev/ttyACM0 en bloques con confirmación y verifica md5.
# Requiere en la cámara el bucle "while IFS= read -r l; do eval "$l"; done" con stty raw -echo.
# uso: camput.py archivo_local ruta_remota
import os, sys, termios, time, select, tty, hashlib

dev = os.environ.get("CAMTTY", "/dev/ttyACM0")
src, dst = sys.argv[1], sys.argv[2]
CH = 2048
data = open(src, "rb").read()
fd = os.open(dev, os.O_RDWR | os.O_NOCTTY)
tty.setraw(fd)
termios.tcflush(fd, termios.TCIOFLUSH)

def wait_for(token, timeout=20):
    buf = b""
    end = time.time() + timeout
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.1)
        if r:
            buf += os.read(fd, 65536)
            if token in buf:
                return buf
    raise TimeoutError("sin respuesta esperando %r; recibido %r" % (token, buf[-200:]))

os.write(fd, (": > %s; echo __R0__\n" % dst).encode())
wait_for(b"__R0__")
t0 = time.time()
for i in range(0, len(data), CH):
    blk = data[i:i + CH]
    os.write(fd, ("echo __G__; head -c %d >> %s; echo __K__\n" % (len(blk), dst)).encode())
    wait_for(b"__G__")
    time.sleep(0.005)
    os.write(fd, blk)
    wait_for(b"__K__")
os.write(fd, ("md5sum %s; echo __M__\n" % dst).encode())
out = wait_for(b"__M__", 60).decode(errors="replace")
os.close(fd)
local = hashlib.md5(data).hexdigest()
ok = local in out
print(("OK " if ok else "ERROR ") + dst, len(data), "bytes en %.1fs" % (time.time() - t0),
      "" if ok else "\nremoto: " + out + "\nlocal: " + local)
sys.exit(0 if ok else 1)
