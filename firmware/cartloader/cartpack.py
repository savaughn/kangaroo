#!/usr/bin/env python3
"""Packs for the cart loader (PACKS.BIN, format in cartloader.h).

A physical-disc pack (roo.lang `trans pack --physical-disc`) is linked for the
SAROO's window at 0x02800000. The RAM cart has no memory there, so the same
program is linked again at 0x02400000 and that BLOB is used, with the pack's
MTCH, ENTR and DISC.

  cartpack.py compile -o cart.elf SRC...          # the pack's sources, cart base
  cartpack.py build -o PACKS.BIN --pack PACK ELF TITLE [--pack ...]

`compile` uses roo.lang's SDK start-up and flags (tools/executable_sdk.py) with
the linker script's base moved; set ROO_LANG if roo.lang isn't next to this repo.
"""
import argparse
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

HERE = Path(__file__).resolve().parent
ROO = Path(os.environ.get('ROO_LANG', HERE.parents[2] / 'roo.lang'))
sys.path.insert(0, str(ROO / 'tools'))
from eng_fmap import parse_pack          # noqa: E402
from toolchain import tool               # noqa: E402

SAROO_BASE = 0x02800000
CART_BASE = 0x02400000
CODE_BASE = 0x027c0000                   # cartloader.h: the loader's cart part
BOOT_MAGIC, BOOT_SIZE = 0x524f4f31, 48
MAGIC, HDR_SECTORS, MAX_PACKS = b'KCP1', 2, 40


def compile_cart(args):
    out = Path(args.output).resolve()
    sdk = ROO / 'sdk'
    sources = [sdk / 'src/start.S', sdk / 'src/helpers.c', *[Path(s).resolve() for s in args.sources]]
    cc = tool('gcc')
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        ld = tmp / 'cart.ld'
        text = (sdk / 'roo.ld').read_text()
        if '0x%08x' % SAROO_BASE not in text:
            raise SystemExit('sdk/roo.ld no longer links at 0x02800000; update cartpack.py')
        ld.write_text(text.replace('0x%08x' % SAROO_BASE, '0x%08x' % CART_BASE))
        objs = []
        for i, src in enumerate(sources):
            obj = tmp / ('%d.o' % i)
            subprocess.run([cc, '-m2', '-Os', '-std=c99', '-ffreestanding', '-fno-builtin',
                            '-Wall', '-Wextra', '-I', sdk / 'include', '-c', src, '-o', obj], check=True)
            objs.append(obj)
        subprocess.run([cc, '-m2', '-nostartfiles', '-nostdlib', '-T', ld, *objs, '-lgcc', '-o', out],
                       check=True)
    print('%s: linked at 0x%08x' % (out, CART_BASE))


def flatten(elf):
    """The ELF's PT_LOAD segments from CART_BASE, BSS as zeros, and its symbols."""
    data = elf.read_bytes()
    if data[:7] != b'\x7fELF\x01\x02\x01':
        raise SystemExit('%s: not a big-endian 32-bit ELF' % elf)
    entry, phoff = struct.unpack_from('>II', data, 24)
    phnum = struct.unpack_from('>H', data, 44)[0]
    if entry != CART_BASE:
        raise SystemExit('%s: entry 0x%08x, not 0x%08x (use cartpack.py compile)' % (elf, entry, CART_BASE))
    segs, end = [], CART_BASE
    for i in range(phnum):
        typ, off, vaddr, paddr, filesz, memsz = struct.unpack_from('>IIIIII', data, phoff + i * 32)
        if typ == 1 and memsz:
            if vaddr < CART_BASE:
                raise SystemExit('%s: segment at 0x%08x is below the cart base' % (elf, vaddr))
            segs.append((vaddr, data[off:off + filesz]))
            end = max(end, vaddr + memsz)
    blob = bytearray(end - CART_BASE)
    for vaddr, src in segs:
        blob[vaddr - CART_BASE:vaddr - CART_BASE + len(src)] = src
    nm = subprocess.check_output([str(tool('nm')), str(elf)], text=True)
    syms = {f[2]: int(f[0], 16) for f in (l.split() for l in nm.splitlines()) if len(f) == 3}
    return blob, syms


def one_pack(pack, elf, title):
    _, sec = parse_pack(Path(pack).read_bytes())
    for tag in (b'MTCH', b'ENTR', b'BLOB', b'DISC'):
        if tag not in sec:
            raise SystemExit('%s: no %s section%s' % (pack, tag.decode(),
                             ' (not a physical-disc pack)' if tag == b'DISC' else ''))
    for tag in sec:
        if tag in (b'FILE', b'FMAP', b'CUES', b'PTCH'):
            raise SystemExit('%s: has %s, which only the SAROO can serve' % (pack, tag.decode()))
    mtch, entr = sec[b'MTCH'], sec[b'ENTR']
    identity = mtch[:16]
    ip_crc, crc, _fad, size = struct.unpack_from('<IIII', mtch, 16)
    entry = struct.unpack_from('<I', entr, 8)[0]
    orig = entr[12:24]
    pack_load, pack_len = struct.unpack_from('<II', sec[b'BLOB'], 0)
    pack_boot = struct.unpack_from('<I', sec[b'DISC'], 0)[0] - 28

    blob, syms = flatten(Path(elf))
    boot = syms.get('_roo_boot_info', syms.get('roo_boot_info'))
    if boot is None:
        raise SystemExit('%s: no roo_boot_info (built without the SDK start-up?)' % elf)
    boot -= CART_BASE
    if struct.unpack_from('>II', blob, boot) != (BOOT_MAGIC, BOOT_SIZE):
        raise SystemExit('%s: roo_boot_info is not an SDK boot record' % elf)
    if len(blob) != pack_len or boot != pack_boot or pack_load != SAROO_BASE:
        raise SystemExit('%s and %s differ in layout (BLOB %d/%d bytes, boot record %#x/%#x); '
                         'build both from the same sources' % (elf, pack, len(blob), pack_len, boot, pack_boot))
    # What trans pack writes into the record (executable_sdk.pack_program); the
    # mode word at +28 stays 0 here and the loader sets it.
    struct.pack_into('>II', blob, boot + 8, entry, len(blob))
    blob[boot + 16:boot + 28] = orig
    struct.pack_into('>I', blob, boot + 28, 0)
    blob[boot + 32:boot + 48] = bytes(16)
    if CART_BASE + ((len(blob) + 2047) & ~2047) > CODE_BASE:
        raise SystemExit('%s: BLOB is %d bytes; the cart holds %d' % (elf, len(blob), CODE_BASE - CART_BASE))
    t = title.encode('ascii')[:31]
    return dict(identity=identity, ip_crc=ip_crc, size=size, crc=crc, entry=entry, orig=orig,
                blob=bytes(blob), mode_off=boot + 28, title=t)


def build(args):
    packs = [one_pack(*p) for p in args.pack]
    if not packs or len(packs) > MAX_PACKS:
        raise SystemExit('1 to %d packs' % MAX_PACKS)
    hdr = bytearray(MAGIC + struct.pack('>III', len(packs), 0, 0))
    body = bytearray()
    for p in packs:
        sector = HDR_SECTORS + len(body) // 2048
        hdr += (p['identity'] + struct.pack('>IIII', p['ip_crc'], p['size'], p['crc'], p['entry']) +
                p['orig'] + struct.pack('>IIIII', CART_BASE, sector, len(p['blob']),
                                        zlib.crc32(p['blob']), p['mode_off']) +
                p['title'].ljust(32, b'\0'))
        body += p['blob'] + bytes(-len(p['blob']) % 2048)
        print('%-31s %s  BLOB %d bytes at 0x%08x, sector %d' %
              (p['title'].decode(), p['identity'].decode('ascii', 'replace'), len(p['blob']), CART_BASE, sector))
    out = bytes(hdr.ljust(HDR_SECTORS * 2048, b'\0')) + bytes(body)
    Path(args.output).write_bytes(out)
    print('%s: %d packs, %d bytes' % (args.output, len(packs), len(out)))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest='cmd', required=True)
    c = sub.add_parser('compile')
    c.add_argument('-o', '--output', required=True)
    c.add_argument('sources', nargs='+')
    b = sub.add_parser('build')
    b.add_argument('-o', '--output', required=True)
    b.add_argument('--pack', nargs=3, action='append', metavar=('PACK', 'ELF', 'TITLE'), required=True)
    a = p.parse_args()
    (compile_cart if a.cmd == 'compile' else build)(a)


if __name__ == '__main__':
    main()
