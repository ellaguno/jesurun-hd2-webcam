#!/bin/bash
# Espera la cámara en FEL, arranca U-Boot + script que carga Linux desde la microSD, espera ttyACM0
U=$(dirname "$(readlink -f "$0")")/../u-boot/u-boot-sunxi-with-spl.bin
S=${BOOTSCR:-$(dirname "$(readlink -f "$0")")/../boot/hd2boot.scr}
for i in $(seq ${1:-120}); do timeout 5 sunxi-fel version >/dev/null 2>&1 && break; sleep 1; done
timeout 5 sunxi-fel version >/dev/null 2>&1 || { echo "no apareció FEL"; exit 1; }
timeout 60 sunxi-fel uboot $U write 0x43100000 $S >/dev/null 2>&1; t0=$(date +%s); echo "U-Boot $(date +%T)"
for i in $(seq 60); do [ -e /dev/ttyACM0 ] && [ -w /dev/ttyACM0 ] && { sleep 3; echo "Linux arriba en $(( $(date +%s)-t0 ))s"; exit 0; }; sleep 1; done; echo "Linux no apareció"; exit 1
