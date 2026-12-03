#!/bin/bash
# Webcam virtual "Jesurun HD2 (WiFi)" en la laptop a partir del stream de red de la cámara.
# uso: webcam-wifi.sh [IP] [contraseña]      (Ctrl+C para detener)
IP=${1:?uso: $0 IP-de-la-camara [contraseña]}
PASS=${2:-}
DEV=/dev/video10
URL="http://$IP:8080/stream"
[ -n "$PASS" ] && URL="http://admin:$PASS@$IP:8080/stream"

if [ ! -e $DEV ]; then
	echo "Cargando v4l2loopback (pide contraseña de sudo)..."
	sudo modprobe v4l2loopback video_nr=10 card_label="Jesurun HD2 (WiFi)" exclusive_caps=1 || exit 1
	sleep 1
fi
echo "Webcam virtual en $DEV ← $IP (Ctrl+C para detener)"
while true; do
	ffmpeg -hide_banner -loglevel warning -f mjpeg -reconnect 1 -i "$URL" \
		-vf format=yuv420p -f v4l2 $DEV
	echo "Conexión perdida; reintentando en 3 s..."
	sleep 3
done
