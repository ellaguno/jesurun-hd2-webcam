#!/bin/sh
# (Re)conecta el WiFi con /mnt/wifi.conf (todas las redes guardadas)
[ -f /mnt/wifi.conf ] || exit 0
killall udhcpc wpa_supplicant 2>/dev/null; sleep 1
mkdir -p /var/run /etc
ip link set wlan0 up
wpa_supplicant -B -D wext -i wlan0 -c /mnt/wifi.conf >/tmp/wpa.log 2>&1
udhcpc -i wlan0 -b -t 10 -T 3 -s /bin/udhcpc.script -x hostname:hd2 >/tmp/dhcp.log 2>&1
