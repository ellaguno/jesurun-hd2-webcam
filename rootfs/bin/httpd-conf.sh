#!/bin/sh
# Genera /etc/httpd.conf: contraseña opcional (usuario admin) desde /mnt/camera.conf
p=$(sed -n 's/^PASSWORD="\{0,1\}\([^"]*\)"\{0,1\}$/\1/p' /mnt/camera.conf 2>/dev/null | tail -1)
{ echo "H:/www"; [ -n "$p" ] && echo "/:admin:$p"; } > /etc/httpd.conf
chmod 600 /etc/httpd.conf
