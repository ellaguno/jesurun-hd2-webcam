echo "== kernel HD2 (todo por FEL) =="
setenv bootargs "console=tty0 rdinit=/init loglevel=7"
bootz 0x42000000 0x43300000 0x43000000
