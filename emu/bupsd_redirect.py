#!/usr/bin/env python3
"""Check the BIOS backup library against a card image that firmware/saturn/bupsd.c points it at.

Runs firmware/saturn/test/bupsd_test.bin in Mednafen (emu/mednafen/ssrun, US BIOS,
the test as an Action Replay 4M Plus ROM cartridge). The test plays a game: it
installs the hook, calls BUP_Init through the vector at 0x06000358 and the
library through the table behind 0x06000354, with the card image in low work RAM
(0x00200000, one data byte per 16-bit word on the odd byte, as the MCU lays it
out in cart SDRAM). The MCU's part is done here: the image goes in with
ssrun --load and comes out with --dump, and bkmodel.py reads it back.

  A  formatted empty card: write two saves, overwrite and refuse a duplicate,
     list, read, verify, re-init
  B  A's card after a "power cycle" (a new process): the saves are there, read
     back and verify; one is deleted
  C  an all-zero card: Stat says unformatted, Format works, then A's steps

This is the library redirect only. It does not run the menu, the MCU or a game,
and says nothing about whether the hook can be installed on a real boot
(firmware/SD_SAVES.md, "Findings").
Usage: bupsd_redirect.py
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile

import bkmodel

HERE = os.path.dirname(os.path.abspath(__file__))
SSRUN = os.path.join(HERE, "mednafen", "ssrun")
ROM = os.path.join(HERE, "..", "firmware", "saturn", "test", "bupsd_test.bin")
CUE = None
B, NB = 0x200, 1024
CARD_ADDR = 0x00200000
RES_ADDR, RES_LEN = 0x060E0000, 0x700

fails = []


def check(cond, what):
    print("  %s: %s" % ("ok  " if cond else "FAIL", what))
    if not cond:
        fails.append(what)


def pattern(n, seed):
    return bytes((seed + i * 7) & 0xFF for i in range(n))


def expand(card):
    """The 512 KB card as the 1 MB image: card byte k at 2k+1."""
    img = bytearray(2 * len(card))
    img[1::2] = card
    return bytes(img)


def run(tmp, name, image):
    """One boot of the test cartridge with image at 0x00200000; returns (results, image after)."""
    out = os.path.join(tmp, "o_" + name)          # a fresh folder: the AR4MP keeps its RAM there
    res, card = os.path.join(tmp, name + ".res"), os.path.join(tmp, name + ".card")
    args = [SSRUN, "--backend", "stock", "--cue", CUE, "--region", "na", "--cart", "ar4mp",
            "--cart-rom", ROM, "--seconds", "22", "--out", out,
            "--dump", "0x%x:0x%x:%s" % (RES_ADDR, RES_LEN, res),
            "--dump", "0x%x:0x100000:%s" % (CARD_ADDR, card)]
    if image is not None:
        path = os.path.join(tmp, name + ".in")
        open(path, "wb").write(image)
        args += ["--load", "0x%x:%s@6" % (CARD_ADDR, path)]
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return open(res, "rb").read(), open(card, "rb").read()


def steps(res):
    """(name, got, want) for every step the test ran; the names are strings in the ROM."""
    rom = open(ROM, "rb").read()
    w = struct.unpack(">%dI" % (len(res) // 4), res)
    s32 = lambda x: x - (1 << 32) if x >> 31 else x
    out = []
    for n in range(0x40):
        a = w[0x100 + n]
        if a:
            out.append((rom[a - 0x02000000:].split(b"\0")[0].decode(), s32(w[0x80 + n]), s32(w[0xC0 + n])))
    return w, out


def report(label, res):
    w, st = steps(res)
    check(w[0] == 0x600DF00D, "%s: the test ran to its end" % label)
    bad = [s for s in st if s[1] != s[2]]
    check(len(st) > 10 and not bad, "%s: %d steps, all as expected%s" % (
        label, len(st), "" if not bad else " (wrong: %s)" % ", ".join("%s got %d want %d" % s for s in bad)))
    return w


def saves(img):
    card = img[1::2]
    return {v[0]: v for v in bkmodel.walk(bytearray(card), B).values()}, card


def main():
    global CUE
    if not os.path.exists(SSRUN) or not os.path.exists(ROM):
        print("skipped: needs emu/mednafen/ssrun (build.sh) and make -C firmware/saturn/test bupsd_test.bin")
        return 0
    bios = os.path.expanduser("~/Documents/bios/mpr-17933.bin")
    if not os.path.exists(bios):
        print("skipped: needs the US BIOS at", bios)
        return 0
    tmp = tempfile.mkdtemp()
    try:
        # A cue file for the BIOS to find a disc in; the test cartridge never reads it.
        open(os.path.join(tmp, "a.bin"), "wb").write(bytes(2352 * 300))
        CUE = os.path.join(tmp, "a.cue")
        open(CUE, "w").write('FILE "a.bin" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n')
        d1, d2 = pattern(100, 3), pattern(3000, 90)

        print("A: formatted empty card")
        res, img = run(tmp, "a", expand(bytes(bkmodel.new_card(B, NB))))
        w = report("A", res)
        sv, card = saves(img)
        check(set(sv) == {"SDTEST01", "SDTEST02"}, "A: the card holds the two saves (%s)" % sorted(sv))
        check(sv.get("SDTEST01", (0,) * 6)[4] == d1 and sv.get("SDTEST02", (0,) * 6)[4] == d2,
              "A: bkmodel reads back the data the test wrote, 100 and 3000 bytes")
        check(card[:B] == bkmodel.SIG * (B // 16), "A: the format block is intact")
        check(img[0] == w[0x46] and w[0x46] == 4, "A: the write counter in the image's first byte counted 4 Write/Format calls (%d)" % img[0])
        check(w[0x47] == 1 and w[0x48] == 1, "A: BUP_Init was caught once and the card went live (%d, %d)" % (w[0x47], w[0x48]))

        print("B: A's card after a power cycle")
        res, img = run(tmp, "b", img)
        report("B", res)
        sv, _ = saves(img)
        check(set(sv) == {"SDTEST02"} and sv["SDTEST02"][4] == d2, "B: SDTEST01 deleted, SDTEST02 intact (%s)" % sorted(sv))

        print("C: all-zero card")
        res, img = run(tmp, "c", None)
        report("C", res)
        sv, _ = saves(img)
        check(set(sv) == {"SDTEST01", "SDTEST02"}, "C: formatted by the BIOS, then the two saves (%s)" % sorted(sv))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print("FAIL: %d" % len(fails) if fails else "PASS, 0 failures")
    return 1 if fails else 0


sys.exit(main())
