#!/bin/bash
# uso: camboot-dtb.sh archivo.dtb  — arranca con DTB enviado por FEL
for i in $(seq 600); do timeout 5 sunxi-fel version >/dev/null 2>&1 && break; sleep 1; done
timeout 60 sunxi-fel uboot $(dirname "$(readlink -f "$0")")/../u-boot/u-boot-sunxi-with-spl.bin write 0x43000000 "$1" write 0x43100000 $(dirname "$(readlink -f "$0")")/../boot/dtbfel.scr >/dev/null 2>&1; t0=$(date +%s); echo "U-Boot $(date +%T)"
for i in $(seq 60); do [ -w /dev/ttyACM0 ] && { sleep 3; echo "Linux arriba en $(( $(date +%s)-t0 ))s"; exit 0; }; sleep 1; done; echo "Linux no apareció"; exit 1
