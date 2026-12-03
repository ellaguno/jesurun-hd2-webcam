# Enciende el sensor Samsung S5K4EC de la Jesurun/HD2 (A10). Correr en la cámara: sh /mnt/sensor_on.sh
# Requiere arranque con iomem=relaxed. Configuración tomada del script.bin original ([csi0_para]).
rmw(){ a=$1; m=$2; v=$3; devmem $a 32 $(( ($(devmem $a) & ~m) | v )); }
r(){ i2cget -f -y 0 0x34 $1; }; w(){ i2cset -f -y 0 0x34 $1 $2; }
D=0x01C2090C   # PH_DAT: NO usar leer-modificar (devuelve nivel del pin); escribir valor completo
# 1) reloj CSI0 24 MHz (OSC24M), gate AHB, pines PE0-PE11 función 3 (CSI0)
rmw 0x01C20064 0x100 0x100; devmem 0x01C20134 32 0x80000000
devmem 0x01C20890 32 0x33333333; rmw 0x01C20894 0xFFFF 0x3333
# 2) PH13 reset, PH16 power_en, PH18 stby(N) como salidas, todo en 0
devmem $D 32 0
rmw 0x01C20900 0x00F00000 0x00100000; rmw 0x01C20904 0x00000F0F 0x00000101
# 3) LDO3 (axp20_pll) con arranque suave 0.7V->2.8V (evita pico que apaga la placa con fuente débil)
w 0x29 0x00; w 0x12 $(( $(r 0x12) | 0x40 ))
n=0; while [ $n -le 84 ]; do w 0x29 $n; usleep 15000; n=$((n+2)); done; w 0x29 0x54
# 4) power_en=1, luego STBYN=1, luego RESETN=1
devmem $D 32 $(( 1<<16 )); usleep 50000
devmem $D 32 $(( (1<<16)|(1<<18) )); usleep 20000
devmem $D 32 $(( (1<<16)|(1<<18)|(1<<13) )); usleep 100000
# 5) verificar ID (esperado 0x4e 0xc0)
i2ctransfer -y 1 w4@0x3c 0x00 0x2C 0x70 0x00; i2ctransfer -y 1 w4@0x3c 0x00 0x2E 0x01 0xA4
echo "S5K4EC FW: $(i2ctransfer -y 1 w2@0x3c 0x0F 0x12 r2)  (esperado 0x4e 0xc0)"
