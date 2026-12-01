#!/usr/bin/env python3
"""Build the cart loader's disc: IP.BIN, a minimal ISO9660 volume with the
program as its first file and PACKS.BIN at LBA 256 (PACK_LBA in cartloader.h),
written as `Cart Loader.iso` (2048-byte sectors) + `Cart Loader.cue`
(MODE1/2048), so a burner writes the EDC/ECC itself.

  mkimage.py --program loader.bin --ip ip.bin --packs PACKS.BIN --out DIR
"""
import argparse, os, struct

LBA_PVD, LBA_TERM, LBA_PT_L, LBA_PT_M, LBA_ROOT, LBA_FILE = 16, 17, 18, 19, 20, 21
PACK_LBA = 256
MIN_SECTORS = 300                 # a 4 s track, the shortest a CD-R takes
NAME = "Cart Loader"


def both32(v):
    return struct.pack("<I", v) + struct.pack(">I", v)


def both16(v):
    return struct.pack("<H", v) + struct.pack(">H", v)


def dirrec(lba, size, name, flags):
    nl = len(name)
    n = 33 + nl + ((33 + nl) & 1)
    r = bytearray(n)
    r[0] = n
    r[2:10] = both32(lba)
    r[10:18] = both32(size)
    r[18:25] = bytes([126, 11, 9, 0, 0, 0, 0])      # 2026-11-09 00:00:00 UTC
    r[25] = flags
    r[28:32] = both16(1)
    r[32] = nl
    r[33:33 + nl] = name
    return bytes(r)


def pad(b, n, fill=b" "):
    return (b + fill * n)[:n]


def sectors_of(data):
    return (len(data) + 2047) // 2048


def build(program, packs, ip):
    nprog, npack = sectors_of(program), sectors_of(packs)
    if LBA_FILE + nprog > PACK_LBA:
        raise SystemExit("program is %d sectors; it must end before LBA %d" % (nprog, PACK_LBA))
    total = max(MIN_SECTORS, PACK_LBA + npack)
    secs = {i: ip[i * 2048:(i + 1) * 2048] for i in range(16)}

    secs[LBA_PT_L] = struct.pack("<BBIH", 1, 0, LBA_ROOT, 1) + b"\x00\x00"
    secs[LBA_PT_M] = struct.pack(">BBIH", 1, 0, LBA_ROOT, 1) + b"\x00\x00"
    # The BIOS boots the first file after "." and "..": the program.
    secs[LBA_ROOT] = (dirrec(LBA_ROOT, 2048, b"\x00", 2) + dirrec(LBA_ROOT, 2048, b"\x01", 2) +
                      dirrec(LBA_FILE, len(program), b"0LOADER.BIN;1", 0) +
                      dirrec(PACK_LBA, len(packs), b"PACKS.BIN;1", 0))

    pvd = bytearray(2048)
    pvd[0] = 1
    pvd[1:6] = b"CD001"
    pvd[6] = 1
    pvd[8:40] = pad(b"SEGA SEGASATURN", 32)
    pvd[40:72] = pad(b"CART_LOADER", 32)
    pvd[80:88] = both32(total)
    pvd[120:124] = both16(1)
    pvd[124:128] = both16(1)
    pvd[128:132] = both16(2048)
    pvd[132:140] = both32(10)
    pvd[140:144] = struct.pack("<I", LBA_PT_L)
    pvd[148:152] = struct.pack(">I", LBA_PT_M)
    pvd[156:190] = dirrec(LBA_ROOT, 2048, b"\x00", 2)
    pvd[190:318] = pad(b"", 128)
    pvd[318:446] = pad(b"KANGAROO", 128)
    pvd[446:702] = pad(b"", 256)
    pvd[702:813] = pad(b"", 111)
    for off in (813, 830):
        pvd[off:off + 17] = b"2026110900000000\x00"
    pvd[847:881] = b"0" * 16 + b"\x00" + b"0" * 16 + b"\x00"
    pvd[881] = 1
    secs[LBA_PVD] = bytes(pvd)
    secs[LBA_TERM] = b"\xffCD001\x01"

    for i in range(nprog):
        secs[LBA_FILE + i] = program[i * 2048:(i + 1) * 2048]
    for i in range(npack):
        secs[PACK_LBA + i] = packs[i * 2048:(i + 1) * 2048]
    return b"".join(secs.get(lba, b"").ljust(2048, b"\x00") for lba in range(total))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--program", required=True)
    ap.add_argument("--ip", required=True)
    ap.add_argument("--packs", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()

    program = open(a.program, "rb").read()
    packs = open(a.packs, "rb").read()
    ip = open(a.ip, "rb").read()
    assert len(ip) <= 16 * 2048
    if packs[:4] != b"KCP1":
        raise SystemExit("%s is not a cartpack.py PACKS.BIN" % a.packs)
    image = build(program, packs, ip.ljust(16 * 2048, b"\x00"))

    os.makedirs(a.out, exist_ok=True)
    with open(os.path.join(a.out, NAME + ".iso"), "wb") as f:
        f.write(image)
    with open(os.path.join(a.out, NAME + ".cue"), "w", newline="") as f:
        f.write('FILE "%s.iso" BINARY\r\n  TRACK 01 MODE1/2048\r\n    INDEX 01 00:00:00\r\n' % NAME)
    print("%s: %d sectors, program %d bytes, PACKS.BIN %d bytes" %
          (os.path.join(a.out, NAME + ".cue"), len(image) // 2048, len(program), len(packs)))


main()
