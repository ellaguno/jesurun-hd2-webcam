#!/bin/bash
# Sube archivos del sistema a la cámara por WiFi y la reinicia.
# uso: camupdate.sh [IP] [contraseña]   (sube boot/uInitrd-hd2; agrega zImage/dtb si cambiaron)
IP=${1:?uso: $0 IP-de-la-camara [contraseña]}; AUTH=(); [ -n "$2" ] && AUTH=(-u "admin:$2")
B="$(dirname "$(readlink -f "$0")")/../boot"
for f in uInitrd-hd2 zImage-hd2 hd2.dtb; do
	[ "$f" = uInitrd-hd2 ] || [ -n "$ALL" ] || continue
	r=$(curl -s -m 180 "${AUTH[@]}" --data-binary @"$B/$f" "http://$IP/cgi-bin/update?f=$f")
	[ "$(echo "$r" | cut -d' ' -f3)" = "$(md5sum < "$B/$f" | cut -c1-32)" ] && echo "OK $f" || { echo "FALLÓ $f: $r"; exit 1; }
done
curl -s -m 10 "${AUTH[@]}" -o /dev/null -d action=reboot "http://$IP/cgi-bin/config" && echo "reiniciando"
