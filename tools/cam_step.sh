# Encendido del S5K4EC por pasos: cam_step.sh 1|2|3|4
rmw(){ a=$1; m=$2; v=$3; devmem $a 32 $(( ($(devmem $a) & ~m) | v )); }
case $1 in
1) # reloj CSI0 24MHz, pines PE función 3, PH13/PH16/PH18 salidas en 0 (todo apagado)
   rmw 0x01C20064 0x100 0x100; devmem 0x01C20134 32 0x80000000
   devmem 0x01C20890 32 0x33333333; rmw 0x01C20894 0xFFFF 0x3333
   rmw 0x01C2090C $(( (1<<13)|(1<<16)|(1<<18) )) 0
   rmw 0x01C20900 0x00F00000 0x00100000; rmw 0x01C20904 0x00000F0F 0x00000101 ;;
2) # LDO3 (axp20_pll, 2.8V) encendido
   i2cset -f -y 0 0x34 0x12 $(( $(i2cget -f -y 0 0x34 0x12) | 0x40 )) ;;
3) # power_en PH16 = 1
   rmw 0x01C2090C $(( 1<<16 )) $(( 1<<16 )) ;;
4) # liberar reset PH13 = 1
   rmw 0x01C2090C $(( 1<<13 )) $(( 1<<13 )) ;;
esac
echo "paso $1 ok: AXP12=$(i2cget -f -y 0 0x34 0x12) PH_DAT=$(devmem 0x01C2090C)"
