#!/bin/bash
# Copia camera.conf y wifi.conf de la cámara (por la consola USB) a ~/jesurun-cam/sd-respaldo/
D="$(dirname "$(readlink -f "$0")")/.."
export CAMTTY=$(ls /dev/ttyACM* 2>/dev/null | head -1)
[ -n "$CAMTTY" ] || { echo "Conecta la cámara por USB."; exit 1; }
mkdir -p "$D/sd-respaldo"; chmod 700 "$D/sd-respaldo"
for f in camera.conf wifi.conf logo.png; do
	python3 -I "$D/tools/camget.py" "cat /mnt/$f" "$D/sd-respaldo/$f" 20 >/dev/null && echo "respaldado $f"
done
chmod 600 "$D/sd-respaldo/"*
