echo "== kernel HD2 propio =="
load mmc 0:1 0x42000000 zImage-hd2
load mmc 0:1 0x43000000 hd2.dtb
load mmc 0:1 0x43300000 uInitrd-hd2
setenv bootargs "console=tty0 rdinit=/init loglevel=7"
bootz 0x42000000 0x43300000 0x43000000
