#!/bin/bash
# Crea una microSD de arranque para la cámara Jesurun HD2 desde cero.
#
#   sudo ./crear-microsd.sh /dev/sdX
#
# - BORRA la tarjeta indicada, crea una partición FAT32 (etiqueta HD2CAM),
#   graba U-Boot (offset 8 KB) y copia kernel, DTB, sistema y script de arranque.
# - Restaura camera.conf y wifi.conf desde sd-respaldo/ si existen.
# - Antes de tocar nada muestra la tarjeta y pide escribir "si".
set -euo pipefail

DIR="$(dirname "$(readlink -f "$0")")"
DEV="${1:-}"
UBOOT="$DIR/u-boot/u-boot-hd2-vbus.bin"
BOOT="$DIR/boot"
RESP="$DIR/sd-respaldo"

[ "$(id -u)" = 0 ] || { echo "Ejecuta con sudo."; exit 1; }
[ -b "$DEV" ] || { echo "Uso: sudo $0 /dev/sdX   (dispositivo de la microSD)"; lsblk -d -o NAME,SIZE,TRAN,MODEL | grep -E "usb|mmc" || true; exit 1; }
case "$DEV" in *[0-9]) [[ "$DEV" == /dev/mmcblk* ]] || { echo "Indica el disco completo (/dev/sdX), no una partición."; exit 1; } ;; esac

for f in "$UBOOT" "$BOOT/zImage-hd2" "$BOOT/hd2.dtb" "$BOOT/uInitrd-hd2" "$BOOT/hd2boot.scr"; do
	[ -s "$f" ] || { echo "Falta $f"; exit 1; }
done

# --- comprobaciones de seguridad ---
name=$(basename "$DEV")
tran=$(lsblk -dno TRAN "$DEV" 2>/dev/null || true)
rm=$(cat /sys/block/$name/removable 2>/dev/null || echo 0)
size=$(lsblk -bdno SIZE "$DEV")
if [ "$tran" != usb ] && [ "$rm" != 1 ] && [[ "$DEV" != /dev/mmcblk* ]]; then
	echo "ABORTO: $DEV no parece una tarjeta removible (tran=$tran removable=$rm)."; exit 1
fi
if [ "$size" -lt 500000000 ] || [ "$size" -gt 140000000000 ]; then
	echo "ABORTO: tamaño raro para una microSD: $((size/1000000)) MB"; exit 1
fi
if grep -q "^$DEV" /proc/mounts && grep "^$DEV" /proc/mounts | grep -q -E " / | /home | /boot"; then
	echo "ABORTO: $DEV está montado como sistema."; exit 1
fi

echo "Se BORRARÁ por completo:"
lsblk -o NAME,SIZE,TRAN,MODEL,LABEL "$DEV"
read -r -p "Escribe 'si' para continuar: " ok
[ "$ok" = si ] || { echo "Cancelado."; exit 1; }

# --- particionar y formatear ---
umount "$DEV"* 2>/dev/null || true
wipefs -a "$DEV" >/dev/null
parted -s "$DEV" mklabel msdos mkpart primary fat32 1MiB 100%
partprobe "$DEV"; sleep 2
PART="${DEV}1"; [[ "$DEV" == /dev/mmcblk* ]] && PART="${DEV}p1"
mkfs.vfat -F 32 -n HD2CAM "$PART" >/dev/null

# --- U-Boot (antes de la partición, offset 8 KB) ---
dd if="$UBOOT" of="$DEV" bs=1024 seek=8 conv=fsync,notrunc status=none

# --- archivos de arranque y configuración ---
MNT=$(mktemp -d)
mount "$PART" "$MNT"
cp "$BOOT/zImage-hd2" "$BOOT/hd2.dtb" "$BOOT/uInitrd-hd2" "$MNT/"
cp "$BOOT/hd2boot.scr" "$MNT/boot.scr"
mkdir -p "$MNT/rec"
[ -f "$RESP/camera.conf" ] && cp "$RESP/camera.conf" "$MNT/" && echo "camera.conf restaurado"
[ -f "$RESP/wifi.conf" ] && cp "$RESP/wifi.conf" "$MNT/" && echo "wifi.conf restaurado"
[ -f "$RESP/logo.png" ] && cp "$RESP/logo.png" "$MNT/" && echo "logo.png restaurado"
sync
ls -l "$MNT"
umount "$MNT"; rmdir "$MNT"
sync
echo "LISTO: microSD de la cámara creada. Ponla en la cámara y enciéndela."
