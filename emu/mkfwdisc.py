#!/usr/bin/env python3
"""Build the SD card tree for fwtest.py.

cards/fw/SAROO/ISO/
  Test Game/test.cue   multi-file cue: ISO9660 MODE1/2048 data + AUDIO .bin
  Alpha.iso            loose .iso (checks list sorting and bare files)
  Zeta.iso, Zeta.lang  a third game with an adjacent pack
  *.lang               translation packs next to the images, for the picker
  TRANS/, trans.txt    packs found by product ID, and saved choices
  mcuapp_saroo.bin, ssfirm_saroo.bin  stand-ins for install.sh's copies of SAROO's files
cards/fw/SAROO/BACKUP/T-22222/ and CONSOLE/ (Manage saves) are empty (the backup cart tests add saves with their own card edits).
cards/fw/SAROO/update/ is left empty: fwtest.py stages firmware files there itself.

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
import zlib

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


def build_pack(secs):
    """A version 1 pack file from (tag, data) sections."""
    off = 12 + len(secs) * 12
    out = b"SRTR" + struct.pack("<HHI", 1, len(secs), off + sum(len(d) for _, d in secs))
    for tag, d in secs:
        out += tag + struct.pack("<II", off, len(d))
        off += len(d)
    return out + b"".join(d for _, d in secs)


def make_pack(iso, first, seed, bad_first_crc=False, disc=None):
    """A real, minimal version 1 pack for the disc image iso: MTCH, ENTR and a 32-byte BLOB.
    first is the data of a file on the disc that is at least three sectors or at least
    112 bytes; the pack patches 12 bytes at offset 100 of its first sector (or the second,
    if it has one). Everything is the loader's own check (trans.c identity_ok).
    disc: None for no DISC section, else the u32 BLOB offset of the mode word (MC_PACK_DISC
    sets it to 1; 0xffffffff for none)."""
    img = open(iso, "rb").read()
    at = img.find(first)
    assert at > 0 and at % 2048 == 0
    first_fad = 150 + at // 2048
    entry_fad = first_fad + (1 if len(first) > 2048 else 0)
    entry_off = 100
    orig = img[(entry_fad - 150) * 2048 + entry_off:][:12]
    mtch = img[0x20:0x30] + struct.pack("<IIII", zlib.crc32(img[:16 * 2048]),
        zlib.crc32(first) ^ (1 if bad_first_crc else 0), first_fad, len(first))
    entr = struct.pack("<IHHI", entry_fad, entry_off, 0, 0x06004000) + orig
    blob = struct.pack("<II", 0x02800000, 32) + pattern(32, seed)
    secs = [(b"MTCH", mtch), (b"ENTR", entr), (b"BLOB", blob)]
    if disc is not None:
        secs.append((b"DISC", struct.pack("<I", disc)))
    return build_pack(secs)


def make_disc_pack(disc_id, seed, disc):
    """A pack for a physical disc that isn't an image on the card (MC_PACK_DISC reads no
    disc): disc_id is the 16 product and version bytes at IP offset 0x20. The CRCs are
    arbitrary; only the product, version, ENTR rules and DISC section matter."""
    assert len(disc_id) == 16
    mtch = disc_id + struct.pack("<IIII", 0x11111111, 0x22222222, 1000, 4096)
    entr = struct.pack("<IHHI", 1000, 100, 0, 0x06004000) + bytes(12)
    blob = struct.pack("<II", 0x02800000, 64) + pattern(64, seed)
    return build_pack([(b"MTCH", mtch), (b"ENTR", entr), (b"BLOB", blob),
                       (b"DISC", struct.pack("<I", disc))])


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

    # A file at the cue's name with .lang: MC_MOUNT sets MOUNT_PACK for it. It isn't a
    # valid pack, so trans_load ignores it; only the lookup and call counts are tested.
    with open(os.path.join(game, "test.lang"), "wb") as f:
        f.write(b"not a pack")

    iso = os.path.join(ROOT, "SAROO", "ISO")
    make_iso(os.path.join(iso, "Alpha.iso"), "T-11111", {"A.TXT": pattern(300, 4)})
    make_iso(os.path.join(iso, "Zeta.iso"), "T-22222", {"Z.BIN": pattern(3000, 5)})

    # Translation packs. Valid ones differ in their BLOB (seed).
    # The picker (Z) lists the packs in a game's own folder that pass the loader's checks
    # for its disc. Test Game: alt.lang and alt2.lang are listed; a
    # pack for another disc (Alpha's), garbage, a matching pack with a wrong first-read
    # CRC and a non-pack extension are not. Alpha and Zeta share /SAROO/ISO: one pack for
    # Alpha and Zeta's adjacent pack. (fwtest.py adds more for the picker's cap of 16.)
    trans = os.path.join(ROOT, "SAROO", "TRANS")
    os.makedirs(trans)
    dat = os.path.join(game, "data.iso")
    first0 = pattern(5000, 1)
    alpha = os.path.join(iso, "Alpha.iso")
    zeta = os.path.join(iso, "Zeta.iso")

    def put(path, data):
        with open(path, "wb") as f:
            f.write(data)

    put(os.path.join(game, "alt.lang"), make_pack(dat, first0, 22))
    put(os.path.join(game, "alt2.lang"), make_pack(dat, first0, 23))
    put(os.path.join(game, "other.lang"), make_pack(alpha, pattern(300, 4), 33))
    put(os.path.join(game, "junk.lang"), b"junk")
    put(os.path.join(game, "badcrc.lang"), make_pack(dat, first0, 55, True))
    put(os.path.join(game, "notes.txt"), b"not a pack")
    put(os.path.join(iso, "alpha2.lang"), make_pack(alpha, pattern(300, 4), 34))
    put(os.path.join(iso, "Zeta.lang"), make_pack(zeta, pattern(3000, 5), 44))
    # /SAROO/TRANS: Test Game's automatic name (found when its adjacent pack is refused).
    # other.lang is what a choice saved as a bare file name refers to: a file here.
    put(os.path.join(trans, "T-99999_V1.000.lang"), make_pack(dat, first0, 11))
    put(os.path.join(trans, "other.lang"), make_pack(alpha, pattern(300, 4), 33))
    # MC_PACK_DISC: a physical disc, T-77777 V1.000, that no image on the card has, so the
    # picker lists it for nothing. Its mode word is at BLOB offset 16.
    put(os.path.join(trans, "T-77777_V1.000.lang"),
        make_disc_pack(b"T-77777   V1.000", 77, 16))

    # The saved choices, as older firmware wrote them (bare names in /SAROO/TRANS):
    # unrelated lines stay, a malformed value is ignored (the valid other.lang line is in
    # force: it exists but isn't for this disc), a pack that is gone, and padding to 8190
    # of the picker's 8192-byte bound so that one save overflows.
    lines = ["# fwtest: the picker's file\n",
             "Alpha.iso = none\n",
             "this line is not a choice\n",
             "Test Game/test.cue = other.lang\n",
             "Test Game/test.cue = ../evil.lang\n",
             "Zeta.iso = missing.lang\n"]
    pad = 8190 - sum(len(l) for l in lines)
    lines.insert(1, "#" + "x" * (pad - 2) + "\n")
    put(os.path.join(ROOT, "SAROO", "trans.txt"), "".join(lines).encode())

    os.makedirs(os.path.join(ROOT, "SAROO", "update"))
    put(os.path.join(ROOT, "SAROO", "mcuapp_saroo.bin"), b"SAROO's own mcuapp, kept by install.sh")
    put(os.path.join(ROOT, "SAROO", "ssfirm_saroo.bin"), b"SAROO's own ssfirm, kept by install.sh")
    shutil.copy(sys.argv[1], os.path.join(ROOT, "SAROO", "ssfirm.bin"))
    with open(os.path.join(ROOT, "SAROO", "saroocfg.txt"), "w") as f:
        f.write("[global]\nlog = 1\n;autostart = last\n;backup = cart\n\n[T-11111]\ncart = 1m\ntiming = fast\nbackup = cart\n\n"
                "[T-22222]\nbackup = cart\n\n[T-99999]\n;backup = off\n")
    # An empty save folder for Zeta (T-22222): the backup cart's load of a folder with nothing in it.
    os.makedirs(os.path.join(ROOT, "SAROO", "BACKUP", "T-22222"))
    os.makedirs(os.path.join(ROOT, "SAROO", "BACKUP", "CONSOLE"))

    info = {"data_sectors": nsec, "audio_index0": audio_fad0, "audio_index1": audio_fad0 + 150,
            "audio_end": audio_fad0 + 150 + na}
    with open(os.path.join(ROOT, "layout.txt"), "w") as f:
        for k, v in info.items():
            f.write("%s %d\n" % (k, v))
    print(info)


main()
