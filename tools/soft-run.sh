#!/bin/bash
$(dirname "$(readlink -f "$0")")/../tools/camboot.sh 900 || exit 1
python3 -I $(dirname "$(readlink -f "$0")")/../tools/camput.py $(dirname "$(readlink -f "$0")")/../tools/ldo3_soft.sh /mnt/ldo3_soft.sh
timeout 20 python3 -I $(dirname "$(readlink -f "$0")")/../tools/cam.py 'sync; sh /mnt/pwr.sh; sh /mnt/cam_step.sh 1; sh /mnt/pwr.sh' 10
echo "--- arranque suave LDO3 ---"
timeout 30 python3 -I $(dirname "$(readlink -f "$0")")/../tools/cam.py 'sh /mnt/ldo3_soft.sh; sh /mnt/pwr.sh' 20
sleep 1; timeout 15 python3 -I $(dirname "$(readlink -f "$0")")/../tools/cam.py 'echo SIGUE_VIVA; sh /mnt/pwr.sh' 8
