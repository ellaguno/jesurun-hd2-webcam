#!/bin/bash
# Graba U-Boot en la microSD de la cámara (offset 8 KB) para que arranque sola, sin la laptop.
# Reemplaza fel-sdboot.sunxi. NO toca la partición FAT (empieza en 1 MiB).
set -euo pipefail
DEV=${1:-/dev/sdb}
IMG="$(dirname "$(readlink -f "$0")")/u-boot-sunxi-with-spl.bin"
size=$(lsblk -bdno SIZE $DEV); tran=$(lsblk -dno TRAN $DEV); label=$(lsblk -no LABEL ${DEV}1 2>/dev/null | head -1 || true)
start=$(cat /sys/block/$(basename $DEV)/$(basename $DEV)1/start)
if [ "$tran" != usb ] || [ "$label" != FELBOOT ] || [ "$size" -lt 50000000000 ] || [ "$size" -gt 70000000000 ]; then
  echo "ABORTO: $DEV no parece la microSD FELBOOT (tran=$tran size=$size label=$label)"; exit 1; fi
isz=$(stat -c %s "$IMG")
[ $(( 8192 + isz )) -lt $(( start * 512 )) ] || { echo "ABORTO: U-Boot ($isz B) no cabe antes de la partición"; exit 1; }
umount ${DEV}* 2>/dev/null || true
dd if="$IMG" of=$DEV bs=1024 seek=8 conv=fsync,notrunc
sync
echo "LISTO: U-Boot grabado. La cámara ya arranca sola desde la microSD."
