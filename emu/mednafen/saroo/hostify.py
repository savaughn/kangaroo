#!/usr/bin/env python3
"""Copy firmware/mcu sources into a build dir, rewritten to build on the host.

    hostify.py <firmware/mcu dir> <out dir> file.c ...

Rewrites, nothing else:
  - #include "fw.h"            -> #include "fw_host.h"
  - FPGA register uses         -> fpga_rd(off) / fpga_wr(off, v)
  - 0x24xxxxxx / 0x30xxxxxx    -> offsets into host_axi / host_ahb
  - (u32) pointer casts        -> (uintptr_t), in audio.c (DMA addresses)
  - #define of a TUNABLES name  -> a host variable with the same default,
                                 so a test can change it (host.c, env vars)

The firmware itself is never modified.
"""
import re
import sys
from pathlib import Path

REGS = {
    'ST_CTRL': 0x04, 'ST_STAT': 0x06, 'FIFO_DATA': 0x08, 'FIFO_STAT': 0x0c,
    'FIFO_RCNT': 0x0e, 'SS_CMD': 0x10, 'SS_ARG': 0x12, 'SS_CTRL': 0x14,
    'RESP1': 0x20, 'RESP2': 0x22, 'RESP3': 0x24, 'RESP4': 0x26,
    'HIRQ': 0x28, 'HIRQ_CLR': 0x2c, 'MEM_STAT': 0x2e,
}

def rewrite_regs(src):
    for name, off in REGS.items():
        # Compound assignment: REG |= x;  REG &= x;
        src = re.sub(r'\b%s\s*(\||&)=\s*([^;]+);' % name,
                     lambda m: 'fpga_wr(0x%02x, fpga_rd(0x%02x) %s (%s));' % (off, off, m.group(1), m.group(2)),
                     src)
        # Plain assignment: REG = x;   (not ==)
        src = re.sub(r'\b%s\s*=(?!=)\s*([^;]+);' % name,
                     lambda m: 'fpga_wr(0x%02x, %s);' % (off, m.group(1)),
                     src)
        # Anything left is a read.
        src = re.sub(r'\b%s\b' % name, 'fpga_rd(0x%02x)' % off, src)
    return src

# Firmware constants a run may override: name -> host variable.
TUNABLES = {'BUSY_US': 'host_busy_us', 'AUTH_CSCT_US': 'host_auth_csct_us',
            'AUTH_DONE_US': 'host_auth_done_us'}

# A host hook at the top of drive.c's seek_time(): with MDFN_SS_CDB_SEEK=mednafen
# it returns Mednafen's seek time instead (a test of how much of a difference
# from Mednafen's CD block is drive timing).
SEEK_HOOK = ('static u32 seek_time(u32 from, u32 to)\n{\n',
             'static u32 seek_time(u32 from, u32 to)\n{\n'
             '\tif(host_seek_mednafen && !drv.fast) return host_seek_time(from, to);\n')

def rewrite_tunables(src):
    for name, var in TUNABLES.items():
        src = re.sub(r'^#define\s+%s\s+(\S+)' % name,
                     lambda m: '#define %s (%s>=0? %s : %s)' % (name, var, var, m.group(1)),
                     src, flags=re.M)
    return src

def rewrite_addrs(src):
    def sub(m):
        v = int(m.group(0), 16)
        base = 'HOST_AXI' if (v >> 24) == 0x24 else 'HOST_AHB'
        return '(%s + 0x%x)' % (base, v & 0xffffff)
    return re.sub(r'\b0x(?:24|30)[0-9a-fA-F]{6}\b', sub, src)

def hostify(name, src, origin):
    src = src.replace('#include "fw.h"', '#include "fw_host.h"')
    # Leave comments and string literals alone; only code is rewritten.
    out = []
    lit = r'(/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\')'
    for part in re.split(lit, src, flags=re.S):
        if part.startswith(('/*', '//', '"', "'")):
            out.append(part)
            continue
        part = rewrite_regs(part)
        part = rewrite_addrs(part)
        part = rewrite_tunables(part)
        part = part.replace(*SEEK_HOOK)
        if name == 'audio.c':
            part = part.replace('(u32)', '(uintptr_t)')
        out.append(part)
    return '#line 1 "%s"\n' % origin + ''.join(out)

def main():
    fwdir, outdir = Path(sys.argv[1]), Path(sys.argv[2])
    outdir.mkdir(parents=True, exist_ok=True)
    for name in sys.argv[3:]:
        src = (fwdir / name).read_text(encoding='utf-8', errors='surrogateescape')
        dst = outdir / name
        new = hostify(name, src, str((fwdir / name).resolve()))
        if not dst.exists() or dst.read_text(encoding='utf-8', errors='surrogateescape') != new:
            dst.write_text(new, encoding='utf-8', errors='surrogateescape')

if __name__ == '__main__':
    main()
