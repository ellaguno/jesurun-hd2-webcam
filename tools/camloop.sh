#!/bin/bash
# Mantiene la cámara arrancada: cada vez que aparece en FEL, carga el sistema HD2 por USB.
while true; do $(dirname "$(readlink -f "$0")")/../tools/camboot-hd2fel.sh 100000; echo "--- $(date +%T)"; sleep 5; done
