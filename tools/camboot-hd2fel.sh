#!/bin/bash
# Arranca el kernel HD2 propio cargando todo por FEL (no necesita archivos en la SD)
U=$(dirname "$(readlink -f "$0")")/../u-boot/u-boot-sunxi-with-spl.bin; B=$(dirname "$(readlink -f "$0")")/../boot
for i in $(seq ${1:-600}); do timeout 5 sunxi-fel version >/dev/null 2>&1 && break; sleep 1; done
timeout 5 sunxi-fel version >/dev/null 2>&1 || { echo "no apareció FEL"; exit 1; }
t0=$(date +%s); timeout 300 sunxi-fel -p uboot $U write 0x42000000 $B/zImage-hd2 write 0x43000000 $B/hd2.dtb write 0x43300000 $B/uInitrd-hd2 write 0x43100000 $B/hd2fel.scr 2>&1 | tr '\r' '\n' | grep -v -E "^ *[0-9.]+%|^$" | tail -2
echo "U-Boot arrancado $(date +%T) (carga $(( $(date +%s)-t0 ))s)"
for i in $(seq 90); do [ -w /dev/ttyACM0 ] && { sleep 3; echo "Linux HD2 arriba"; exit 0; }; sleep 1; done; echo "no apareció ttyACM0"; exit 1
