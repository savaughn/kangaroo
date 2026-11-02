#!/usr/bin/env python3
"""Build the SD card tree for fwtest.py.

cards/fw/SAROO/ISO/
  Test Game/test.cue   multi-file cue: ISO9660 MODE1/2048 data + AUDIO .bin
  Alpha.iso            loose .iso (checks list sorting and bare files)

The data track is a real ISO9660 image (hdiutil makehybrid) with an IP.BIN
header in sector 0. The audio track stores its 2 s pregap (INDEX 00) and every
sample word carries the sector's FAD, so the test can tell which sector the
I2S DMA is playing.
Usage: mkfwdisc.py SSFIRM.bin
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "cards", "fw")


def ip_header(product):
    h = (b"SEGA SEGASATURN " b"SEGA ENTERPRISES" + product.ljust(10).encode() + b"V1.000"
         b"20261031" b"CD-1/1  " b"J               " b"J               "
         b"FW TEST DISC".ljust(112))
    return h + bytes(2048 - len(h))


def make_iso(path, product, files):
    src = tempfile.mkdtemp()
    for name, data in files.items():
        p = os.path.join(src, name)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data)
    subprocess.run(["hdiutil", "makehybrid", "-quiet", "-iso", "-iso-volume-name", "FWTEST",
                    "-o", path, src], check=True)
    shutil.rmtree(src)
    img = bytearray(open(path, "rb").read())
    img[0:2048] = ip_header(product)
    open(path, "wb").write(img)
    return len(img) // 2048


def pattern(n, seed):
    return bytes((seed + i * 7) & 0xFF for i in range(n))


def main():
    shutil.rmtree(ROOT, ignore_errors=True)
    game = os.path.join(ROOT, "SAROO", "ISO", "Test Game")
    os.makedirs(game)

    nsec = make_iso(os.path.join(game, "data.iso"), "T-99999", {
        "0.BIN": pattern(5000, 1),
        "DATA/FILE1.DAT": pattern(9000, 2),
        "DATA/FILE2.DAT": pattern(3000, 3),
    })
    audio_fad0 = 150 + nsec            # INDEX 00 of track 2
    na = 225                           # 3 s of audio after INDEX 01
    with open(os.path.join(game, "audio.bin"), "wb") as f:
        for i in range(150 + na):
            fad = audio_fad0 + i
            f.write(struct.pack("<I", fad) * (2352 // 4))
    with open(os.path.join(game, "test.cue"), "w") as f:
        f.write('FILE "data.iso" BINARY\n'
                '  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n'
                'FILE "audio.bin" BINARY\n'
                '  TRACK 02 AUDIO\n    INDEX 00 00:00:00\n    INDEX 01 00:02:00\n')

    # A file at the cue's name with .eng: MC_MOUNT sets MOUNT_PACK for it. It isn't a
    # valid pack, so trans_load ignores it; only the lookup and call counts are tested.
    with open(os.path.join(game, "test.eng"), "wb") as f:
        f.write(b"not a pack")

    make_iso(os.path.join(ROOT, "SAROO", "ISO", "Alpha.iso"), "T-11111", {"A.TXT": b"alpha"})

    shutil.copy(sys.argv[1], os.path.join(ROOT, "SAROO", "ssfirm.bin"))
    with open(os.path.join(ROOT, "SAROO", "saroocfg.txt"), "w") as f:
        f.write("[global]\nlog = 1\n;autostart = last\n\n[T-11111]\ncart = 1m\ntiming = fast\n")

    info = {"data_sectors": nsec, "audio_index0": audio_fad0, "audio_index1": audio_fad0 + 150,
            "audio_end": audio_fad0 + 150 + na}
    with open(os.path.join(ROOT, "layout.txt"), "w") as f:
        for k, v in info.items():
            f.write("%s %d\n" % (k, v))
    print(info)


main()
