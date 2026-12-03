# Arranque suave de LDO3: 0.7V -> 2.8V en pasos de 25mV (reg 0x29: V = 0.7 + 0.025*n)
r(){ i2cget -f -y 0 0x34 $1; }
w(){ i2cset -f -y 0 0x34 $1 $2; }
w 0x29 0x00
w 0x12 $(( $(r 0x12) | 0x40 ))
n=0
while [ $n -le 84 ]; do
  w 0x29 $n
  usleep 15000
  n=$((n+2))
done
w 0x29 0x54
echo "LDO3 suave OK: 0x12=$(r 0x12) 0x29=$(r 0x29)"
