#!/usr/bin/env python3
"""Write a small synthetic Saturn disc: track 1 MODE1/2352 data, track 2 audio.

Every data sector's user area starts with its FAD (big-endian u32) so a
reader can check it got the right sector; sector 0 carries an IP.BIN header.
Usage: mkdisc.py OUTDIR [data_sectors] [audio_sectors]
"""
import os
import struct
import sys


def bcd(n):
    return ((n // 10) << 4) | (n % 10)


def mode1_sector(fad, user):
    m, s, f = fad // 4500, (fad // 75) % 60, fad % 75
    return (b"\x00" + b"\xff" * 10 + b"\x00" + bytes([bcd(m), bcd(s), bcd(f), 1])
            + user + bytes(288))   # EDC/ECC left zero; SAROO doesn't check


def msf(n):
    return n // 4500, (n // 75) % 60, n % 75


def main():
    out = sys.argv[1]
    nd = int(sys.argv[2]) if len(sys.argv) > 2 else 600
    na = int(sys.argv[3]) if len(sys.argv) > 3 else 300
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, "test.bin"), "wb") as f:
        for i in range(nd):
            fad = 150 + i
            user = bytearray(2048)
            if i == 0:
                hdr = (b"SEGA SEGASATURN SEGA ENTERPRISES"
                       b"T-99999   V1.000" b"20261030CD-1/1  " b"J               "
                       b"J               " b"EMULATOR TEST DISC")
                user[:len(hdr)] = hdr
            else:
                user[:4] = struct.pack(">I", fad)
                user[4:2048] = bytes((fad + j) & 0xFF for j in range(4, 2048))
            f.write(mode1_sector(fad, bytes(user)))
        f.write(bytes(2352 * 150))       # 2 s pregap (INDEX 00), stored like real rips
        for i in range(na):
            fad = 150 + nd + 150 + i
            f.write(struct.pack("<I", fad) * (2352 // 4))
    with open(os.path.join(out, "test.cue"), "w") as f:
        f.write('FILE "test.bin" BINARY\n'
                '  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n'
                '  TRACK 02 AUDIO\n'
                '    INDEX 00 %02d:%02d:%02d\n' % msf(nd) +
                '    INDEX 01 %02d:%02d:%02d\n' % msf(nd + 150))


main()
