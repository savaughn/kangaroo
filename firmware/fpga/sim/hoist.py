"""Copy RTL with wire/reg declarations moved above their first use.

Quartus accepts use-before-declaration; Icarus does not. Plain declarations
are moved to just after the last port declaration. With --wires, a wire with
an initialiser (possibly over several lines) is split: the bare declaration
is hoisted and `assign name = expr;` stays where it was.
Usage: python3 hoist.py [--wires] <src.v> <dst.v>
"""
import re, sys
args = [a for a in sys.argv[1:] if not a.startswith('--')]
wires = '--wires' in sys.argv
src, dst = args
lines = open(src).read().split('\n')
decl = re.compile(r'^\s*(wire|reg)\b[^=;]*;\s*(//.*)?$')
winit = re.compile(r'^(\s*)wire\s*(\[[^\]]*\])?\s*(\w+)\s*=\s*(.*)$')
port = re.compile(r'^\s*(input|output|inout)\b')
last_port = max(i for i, l in enumerate(lines) if port.match(l))
moved, rest = [], []
i = 0
while i < len(lines):
	l = lines[i]
	if i > last_port and decl.match(l):
		moved.append(l)
	elif wires and i > last_port and winit.match(l):
		m = winit.match(l)
		full = [l]
		while not full[-1].split('//')[0].rstrip().endswith(';'):
			i += 1
			full.append(lines[i])
		moved.append('\twire%s %s;' % ((' ' + m.group(2)) if m.group(2) else '', m.group(3)))
		full[0] = '%sassign %s = %s' % (m.group(1), m.group(3), m.group(4))
		rest.extend(full)
	else:
		rest.append(l)
	i += 1
out = rest[:last_port+1] + ['', '\t// (hoisted for simulation)'] + moved + rest[last_port+1:]
open(dst, 'w').write('\n'.join(out))
