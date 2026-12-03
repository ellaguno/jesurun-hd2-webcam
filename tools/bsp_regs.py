#!/usr/bin/env python3
# Extrae tablas regval_list del driver BSP de Allwinner (s5k4ec.c), respetando #if 0/#else/#endif y comentarios.
# uso: bsp_regs.py s5k4ec_bsp.c tabla [tabla...]  -> imprime "ADDR VAL" por línea (hex)
import re, sys
src = open(sys.argv[1], encoding='latin-1').read()
src = re.sub(r'/\*.*?\*/', '', src, flags=re.S)
lines = []
stack = []  # pila de (activo)
for ln in src.split('\n'):
    s = ln.strip()
    m = re.match(r'#\s*if\s+(\d+)', s)
    if m: stack.append(m.group(1) != '0'); continue
    if re.match(r'#\s*if(n?def)?\b', s): stack.append(True); continue
    if re.match(r'#\s*else', s):
        if stack: stack[-1] = not stack[-1]
        continue
    if re.match(r'#\s*endif', s):
        if stack: stack.pop()
        continue
    if all(stack): lines.append(re.sub(r'//.*', '', ln))
code = '\n'.join(lines)
def table(name):
    m = re.search(r'struct\s+regval_list\s+' + re.escape(name) + r'\s*\[\]\s*=\s*\{(.*?)\n\};', code, flags=re.S)
    if not m: sys.exit('no encontrada: ' + name)
    return [(int(a, 16), int(v, 16)) for a, v in re.findall(r'\{\s*(0x[0-9a-fA-F]+)\s*,\s*(0x[0-9a-fA-F]+)\s*\}', m.group(1))]
for t in sys.argv[2:]:
    for a, v in table(t):
        print('%04x %04x' % (a, v))
