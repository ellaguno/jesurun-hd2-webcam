#!/bin/bash
# Prepara la microSD (/dev/sdb, MJ_CAM 57.8G) para arrancar el Allwinner A10 en modo FEL.
# BORRA todo el contenido de la tarjeta.
set -euo pipefail
DEV=/dev/sdb
IMG="$(dirname "$(readlink -f "$0")")/fel-sdboot.sunxi"

# Comprobaciones de seguridad: que sea la tarjeta esperada
size=$(lsblk -bdno SIZE $DEV)
tran=$(lsblk -dno TRAN $DEV)
label=$(lsblk -no LABEL ${DEV}1 2>/dev/null | head -1 || true)
if [ "$tran" != "usb" ] || [ "$size" -lt 50000000000 ] || [ "$size" -gt 70000000000 ] || [ "$label" != "MJ_CAM" ]; then
  echo "ABORTO: $DEV no parece la microSD MJ_CAM de ~58 GB (tran=$tran size=$size label=$label)"; exit 1
fi
[ "$(stat -c %s "$IMG")" = 8192 ] || { echo "ABORTO: $IMG no mide 8192 bytes"; exit 1; }

apt-get install -y sunxi-tools

umount ${DEV}* 2>/dev/null || true
wipefs -a ${DEV}1 || true
wipefs -a $DEV
parted -s $DEV mklabel msdos mkpart primary fat32 1MiB 100%
partprobe $DEV; sleep 2
mkfs.vfat -F 32 -n FELBOOT ${DEV}1
dd if="$IMG" of=$DEV bs=1024 seek=8 conv=fsync,notrunc
sync
echo "LISTO: microSD preparada para modo FEL. Ya puedes sacarla."
