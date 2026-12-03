# Estado de alimentación del AXP209: entradas ACIN/VBUS, voltajes y corrientes
r(){ i2cget -f -y 0 0x34 $1; }
i2cset -f -y 0 0x34 0x82 $(( $(r 0x82) | 0x3C ))   # ADC: ACIN V/I + VBUS V/I
usleep 100000
v12(){ echo $(( ($(r $1)<<4) | ($(r $2)&0xF) )); }
s=$(r 0x00); p=$(r 0x30)
echo "0x00=$s ACIN(pres=$(( (s>>7)&1 )) usable=$(( (s>>6)&1 ))) VBUS(pres=$(( (s>>5)&1 )) usable=$(( (s>>4)&1 ))) fuente_arranque=$(( s&1 ))"
echo "0x30=$p VBUS->IPSOUT forzado=$(( (p>>7)&1 )) VHOLD_en=$(( (p>>6)&1 )) VHOLD=$(( 4000+((p>>3)&7)*100 ))mV limite=$(( p&3 )) (0=900mA 1=500mA 2=100mA 3=sin limite)"
echo "ACIN: $(( $(v12 0x56 0x57)*17/10 )) mV $(( $(v12 0x58 0x59)*625/1000 )) mA | VBUS: $(( $(v12 0x5A 0x5B)*17/10 )) mV $(( $(v12 0x5C 0x5D)*375/1000 )) mA"
