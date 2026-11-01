"""Copy stock RTL with plain wire/reg declarations moved above their first use.

Quartus accepts use-before-declaration; Icarus does not. Only declarations
without an initialiser are moved, to just after the last port declaration.
Usage: python3 hoist.py <src.v> <dst.v>
"""
import re, sys
src, dst = sys.argv[1], sys.argv[2]
lines = open(src).read().split('\n')
decl = re.compile(r'^\s*(wire|reg)\b[^=;]*;\s*(//.*)?$')
port = re.compile(r'^\s*(input|output|inout)\b')
last_port = max(i for i, l in enumerate(lines) if port.match(l))
moved = [l for i, l in enumerate(lines) if i > last_port and decl.match(l)]
rest = [l for i, l in enumerate(lines) if not (i > last_port and decl.match(l))]
out = rest[:last_port+1] + ['', '\t// (hoisted for simulation)'] + moved + rest[last_port+1:]
open(dst, 'w').write('\n'.join(out))
