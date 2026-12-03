# Mide ACIN (voltaje y corriente) del AXP209
r(){ i2cget -f -y 0 0x34 $1; }
i2cset -f -y 0 0x34 0x82 $(( $(r 0x82) | 0x30 ))
usleep 100000
v=$(( ($(r 0x56)<<4) | ($(r 0x57)&0xF) )); c=$(( ($(r 0x58)<<4) | ($(r 0x59)&0xF) ))
echo "ACIN: $(( v*17/10 )) mV, $(( c*625/1000 )) mA"
