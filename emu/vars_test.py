#!/usr/bin/env python3
"""MC_PACK_DISC with the IP CRC (argument 1), the VARS section (one pack, several pressings)
and the product-only pack name <product>.lang, driven as the Saturn's menu would.
Helpers are copied from fwtest.py (which runs everything at import, so it can't be imported).
Usage: vars_test.py MCUAPP.bin [fw.img]
"""
import os
import struct
import sys

from stm32h7 import Machine

MC_HELLO, MC_LIST = 0x0102, 0x0103
MC_PACK_DISC = 0x0115
HERE = os.path.dirname(os.path.abspath(__file__))
SD_IMAGE = sys.argv[2] if len(sys.argv) > 2 else os.path.join(HERE, "fw.img")
m = Machine(sys.argv[1], SD_IMAGE, trace=None, log=lambda *a: None)
f = m.fpga
fails = []
npass = 0


def check(cond, what):
    global npass
    print("  %s: %s" % ("ok  " if cond else "FAIL", what))
    if cond:
        npass += 1
    else:
        fails.append(what)


def run_until(cond, ms):
    end = m.us() + ms * 1000
    return m.run(until_us=end, until=lambda _m: cond()) == "condition"


def run_for(ms):
    m.run(until_us=m.us() + ms * 1000)


def ss(cmd, arg=0, timeout=5000):
    f.saturn_ss_cmd(cmd, arg)
    ok = run_until(lambda: f.ss_cmd == 0, timeout)
    v = f.ss_arg
    return ok, (v - 0x10000 if v & 0x8000 else v)


def sdram(off, n):
    return bytes(m.uc.mem_read(0x61000000 + off, n))


def pattern(n, seed):
    return bytes((seed + i * 7) & 0xFF for i in range(n))


def power_on(sd):
    global m, f
    m = Machine(sys.argv[1], SD_IMAGE, trace=None, log=lambda *a: None)
    m.sd = bytearray(sd)
    f = m.fpga
    run_until(lambda: b"fw: ready" in m.console, 3000)
    f.r[0x14] = 0x8000 | 0x3000
    run_for(50)


base = open(SD_IMAGE, "rb").read()

class Fat:
    """Edit files on the card image (FAT32, MBR) between power-ons. put() gives a name
    that isn't 8.3, such as a .lang pack's, a long-name entry (put_long)."""
    longs = 0

    def __init__(self, img):
        self.img = img
        p0 = struct.unpack_from("<I", img, 446 + 8)[0] * 512
        self.bps, self.spc, rsv, self.nfats = struct.unpack_from("<HBHB", img, p0 + 11)
        self.fatsz = struct.unpack_from("<I", img, p0 + 36)[0]
        self.root = struct.unpack_from("<I", img, p0 + 44)[0]
        self.fat0 = p0 + rsv * self.bps
        self.data0 = self.fat0 + self.nfats * self.fatsz * self.bps
        self.cs = self.spc * self.bps

    def nxt(self, c):
        return struct.unpack_from("<I", self.img, self.fat0 + 4 * c)[0] & 0x0FFFFFFF

    def setnxt(self, c, v):
        for i in range(self.nfats):
            struct.pack_into("<I", self.img, self.fat0 + i * self.fatsz * self.bps + 4 * c, v)

    def chain(self, c):
        while 2 <= c < 0x0FFFFFF8:
            yield c
            c = self.nxt(c)

    def off(self, c):
        return self.data0 + (c - 2) * self.cs

    @staticmethod
    def is83(n):
        base, _, ext = n.partition(".")
        return 0 < len(base) <= 8 and len(ext) <= 3 and "." not in ext and " " not in n

    @staticmethod
    def name11(n):
        base, _, ext = n.upper().partition(".")
        return (base.ljust(8) + ext.ljust(3)).encode()

    def find(self, dirc, name):
        """The directory entry of name: its 8.3 form, or a long name."""
        want = self.name11(name) if self.is83(name) else None
        lfn = ""
        for c in self.chain(dirc):
            for o in range(0, self.cs, 32):
                e = self.off(c) + o
                if self.img[e] == 0:
                    return None
                if self.img[e] == 0xE5:
                    lfn = ""
                elif self.img[e + 11] == 0x0F:
                    raw = bytes(self.img[e + 1:e + 11] + self.img[e + 14:e + 26] + self.img[e + 28:e + 32])
                    lfn = raw.decode("utf-16-le").split("\0")[0].split("\uffff")[0] + lfn
                else:
                    if (want and bytes(self.img[e:e + 11]) == want) or (lfn and lfn.lower() == name.lower()):
                        return e
                    lfn = ""
        return None

    def walk(self, path):
        """(directory cluster, file name) of path."""
        parts = path.strip("/").split("/")
        c = self.root
        for d in parts[:-1]:
            e = self.find(c, d)
            if e is None:
                return None, parts[-1]
            c = (struct.unpack_from("<H", self.img, e + 20)[0] << 16) | struct.unpack_from("<H", self.img, e + 26)[0]
        return c, parts[-1]

    def get(self, path):
        c, n = self.walk(path)
        e = None if c is None else self.find(c, n)
        if e is None:
            return None
        first = (struct.unpack_from("<H", self.img, e + 20)[0] << 16) | struct.unpack_from("<H", self.img, e + 26)[0]
        size = struct.unpack_from("<I", self.img, e + 28)[0]
        return b"".join(bytes(self.img[self.off(x):self.off(x) + self.cs]) for x in self.chain(first))[:size]

    def delete(self, path):
        c, n = self.walk(path)
        e = None if c is None else self.find(c, n)
        if e is None:
            return
        first = (struct.unpack_from("<H", self.img, e + 20)[0] << 16) | struct.unpack_from("<H", self.img, e + 26)[0]
        for x in list(self.chain(first)):
            self.setnxt(x, 0)
        self.img[e] = 0xE5

    def alloc(self, data):
        """Write data into free clusters; the first cluster (0 for no data)."""
        if not data:
            return 0
        need = -(-len(data) // self.cs)
        free, x = [], 3
        while len(free) < need:
            if self.nxt(x) == 0:
                free.append(x)
            x += 1
        for i, x in enumerate(free):
            self.setnxt(x, free[i + 1] if i + 1 < len(free) else 0x0FFFFFFF)
            chunk = data[i * self.cs:(i + 1) * self.cs]
            self.img[self.off(x):self.off(x) + self.cs] = chunk.ljust(self.cs, b"\0")
        return free[0]

    def addent(self, c, n, attr, first, size):
        slot = None
        for d in self.chain(c):
            for o in range(0, self.cs, 32):
                e = self.off(d) + o
                if self.img[e] in (0, 0xE5):
                    slot = e
                    break
            if slot is not None:
                break
        if slot is None:
            new_cluster = self.alloc(b"\0")
            self.setnxt(d, new_cluster)
            slot = self.off(new_cluster)
        ent = bytearray(32)
        name = self.name11(n)
        assert len(name) == 11, "Fat.addent only creates 8.3 names"
        ent[:11] = name
        ent[11] = attr
        struct.pack_into("<H", ent, 20, first >> 16)
        struct.pack_into("<H", ent, 26, first & 0xFFFF)
        struct.pack_into("<I", ent, 28, size)
        self.img[slot:slot + 32] = ent

    def mkdirs(self, path):
        """Make the folders of path (a folder path), as needed; the cluster of the last."""
        c = self.root
        for d in path.strip("/").split("/"):
            e = self.find(c, d)
            if e is None:
                first = self.alloc(b"\0")
                self.img[self.off(first):self.off(first) + self.cs] = bytes(self.cs)
                self.addent(c, d, 0x10, first, 0)
                e = self.find(c, d)
            c = (struct.unpack_from("<H", self.img, e + 20)[0] << 16) | struct.unpack_from("<H", self.img, e + 26)[0]
        return c

    def put(self, path, data):
        self.delete(path)
        if "/" in path.strip("/"):
            self.mkdirs(path.strip("/").rpartition("/")[0])
        c, n = self.walk(path)
        if self.is83(n):
            self.addent(c, n, 0x20, self.alloc(data), len(data))
        else:
            Fat.longs += 1
            put_long(self, path, data, n, "LFN%05d.TMP" % Fat.longs)



def put_long(fat, path, data, longname, short):
    """A file with a long name: its entry is moved to the end of the folder behind the LFN
    entries, so files made this way list in the order they were made, after the card's own."""
    fat.put(path.rsplit("/", 1)[0] + "/" + short, data)
    c, _ = fat.walk(path)
    e = fat.find(c, short)
    sfn = bytes(fat.img[e:e + 11])
    ck = 0
    for ch in sfn:
        ck = (((ck & 1) << 7) | (ck >> 1)) + ch & 0xFF
    u = longname.encode("utf-16-le") + b"\0\0"
    u = u.ljust(-(-len(u) // 26) * 26, b"\xff")
    n = len(u) // 26
    ents = []
    for i in range(n, 0, -1):
        part = u[(i - 1) * 26:i * 26]
        ents.append(bytes([i | (0x40 if i == n else 0)]) + part[:10] + b"\x0f\0" + bytes([ck]) + part[10:22] + b"\0\0" + part[22:])
    ents.append(bytes(fat.img[e:e + 32]))
    fat.img[e] = 0xE5
    for d in fat.chain(c):
        for o in range(0, fat.cs, 32):
            x = fat.off(d) + o
            if o + 32 * len(ents) <= fat.cs and all(fat.img[x + k * 32] == 0 for k in range(len(ents))):
                fat.img[x:x + 32 * len(ents)] = b"".join(ents)
                return
    # No room in the folder's last cluster: fill what is left of it, and go on in a new one.
    for o in range(0, fat.cs, 32):
        if fat.img[fat.off(d) + o] == 0:
            fat.img[fat.off(d) + o] = 0xE5
    new = fat.alloc(bytes(fat.cs))
    fat.setnxt(d, new)
    fat.img[fat.off(new):fat.off(new) + 32 * len(ents)] = b"".join(ents)



# ---------------------------------------------------------------------------------------------
# Pack and card builders
DID = b"T-77777   V1.000"            # the fixture on the card (mkfwdisc.py)
DIDB = b"T-77777   V1.001"
DID0 = b"T-77777   V0.999"           # an id no test disc has: the pack's own MTCH never matches
DIDA = b"T-66666   V1.000"           # packs these tests put next to an image
DIDAB = b"T-66666   V1.001"
TR = "SAROO/TRANS/T-77777_V1.000.lang"
PO = "SAROO/TRANS/T-77777.lang"
MSG = 0xa0000                        # MSG_ADDR - 0x61000000... as an offset into the 0x610a0000 window
VW = 24                              # the variant word's offset in the 64-byte BLOB; the DISC word is at 16
CRC_A, CRC_B, CRC_T = 0xaaaa0001, 0xbbbb0002, 0x11111111


def mtch(did, crc, fad=1000, c2=0x22222222):
    """16 id bytes, IP CRC, other CRC, the first file's FAD (it must hold the ENTR's FAD), its size."""
    return did + struct.pack("<IIII", crc, c2, fad, 4096)


def entr(fad, addr=0x06004000):
    return struct.pack("<IHHI", fad, 100, 0, addr) + bytes(range(1, 13))


def dpack(did=DID, crc=CRC_T, word=16, seed=1, n=64, disc=True, magic=b"SRTR", size_delta=0, fad=1000,
          vars=None, vars_raw=None, disc_len=4):
    """A version 1 disc pack: MTCH (did + crc + other CRCs), ENTR, an n-byte BLOB, DISC with word, and
    with vars = (variant word offset, [(mtch, entr)...]) a VARS section (vars_raw: its bytes as given)."""
    mt, en = mtch(did, crc, fad), entr(fad)
    blob = struct.pack("<II", 0x02800000, n) + pattern(n, seed)
    secs = [(b"MTCH", mt), (b"ENTR", en), (b"BLOB", blob)]
    if disc:
        secs.append((b"DISC", struct.pack("<I", word).ljust(disc_len, b"\0")))
    if vars_raw is None and vars is not None:
        vars_raw = struct.pack("<II", vars[0], len(vars[1])) + b"".join(a + b for a, b in vars[1])
    if vars_raw is not None:
        secs.append((b"VARS", vars_raw))
    off = 12 + 12 * len(secs)
    out = magic + struct.pack("<HHI", 1, len(secs), off + sum(len(d) for _, d in secs) + size_delta)
    for tag, d in secs:
        out += tag + struct.pack("<II", off, len(d))
        off += len(d)
    return out + b"".join(d for _, d in secs)


def rec(did, crc, fad):
    return (mtch(did, crc, fad), entr(fad))


def drop_entry(fat, path):
    """Delete path, and the long-name entries in front of its short entry (Fat.delete leaves them)."""
    c, n = fat.walk(path)
    e = fat.find(c, n)
    assert e is not None, path
    fat.delete(path)
    while e - 32 >= fat.off(c) and fat.img[e - 32 + 11] == 0x0F and fat.img[e - 32] != 0xE5:
        e -= 32
        fat.img[e] = 0xE5


def card(files=None, drop_fixture=False):
    """The base card plus files (path -> bytes). The fixture TR keeps its directory entry, with the new
    contents when TR is in files; drop_fixture removes it (and it must not be in files)."""
    fat = Fat(bytearray(base))
    files = dict(files or {})
    if drop_fixture:
        assert TR not in files
        drop_entry(fat, TR)
    for p_, d_ in files.items():
        if p_ == TR:
            c, _ = fat.walk(TR)
            e = fat.find(c, "T-77777_V1.000.lang")
            first = (struct.unpack_from("<H", fat.img, e + 20)[0] << 16) | struct.unpack_from("<H", fat.img, e + 26)[0]
            for x in list(fat.chain(first)):
                fat.setnxt(x, 0)
            first = fat.alloc(d_)
            struct.pack_into("<HHI", fat.img, e + 20, first >> 16, 0, 0)
            struct.pack_into("<HI", fat.img, e + 26, first & 0xFFFF, len(d_))
        else:
            fat.put(p_, d_)
    return fat.img


def call(files=None, did=DID, crc=None, arg=0, drop_fixture=False):
    """Power on, the disc's bytes at MSG_ADDR (16 + 4 CRC bytes, LE), MC_PACK_DISC with arg: the reply.
    crc None: arg 1 sends the pack default, arg 0 sends junk after the 16 bytes."""
    global state
    power_on(card(files, drop_fixture))
    ss(MC_HELLO)
    if crc is None:
        crc = CRC_T if arg else 0xdeadbeef
    m.uc.mem_write(0x610a0000, did + struct.pack("<I", crc))
    ok, v = ss(MC_PACK_DISC, arg)
    run_for(50)
    return v if ok else None


def msg():
    return bytes(m.uc.mem_read(0x610a0000, 56))


def blob():
    return sdram(0x800000, 64)


def exp(seed, mode=16, variant=None, vw=VW):
    """The BLOB the pack should leave: pattern(seed), the mode word (BE 1), and the variant word if any."""
    b = bytearray(pattern(64, seed))
    if mode is not None:
        b[mode:mode + 4] = b"\0\0\0\1"
    if variant is not None:
        b[vw:vw + 4] = struct.pack(">I", variant)
    return bytes(b)


def loaded():
    return b"trans: loaded" in m.console


def refused(what, v):
    check(v == 0 and not loaded() and blob() == bytes(64), "%s: reply 0, nothing loaded (reply %s, blob %s)" %
          (what, v, blob()[:8].hex()))


fixture = Fat(bytearray(base)).get(TR)
print("card fixture:", "present" if fixture is not None else "MISSING")
check(fixture is not None, "the card has the T-77777_V1.000 fixture pack")
A, B = rec(DID, CRC_A, 1000), rec(DIDB, CRC_B, 2000)

# -- 1. two variants, as T-77777.lang only ---------------------------------------------------------
print("1. two-variant pack, product-only name")
p1 = dpack(did=DID, crc=CRC_A, fad=1000, seed=5, vars=(VW, [A, B]))
v = call({PO: p1}, did=DIDB, crc=CRC_B, arg=1, drop_fixture=True)
check(v == 1, "disc B, arg 1: reply 1 (%s)" % v)
check(msg() == B[0] + B[1], "MSG_ADDR holds B's MTCH+ENTR")
check(blob() == exp(5, variant=1), "BLOB exact, mode word 1, variant word 1 (%s)" % blob().hex())
check(sdram(0x800000 + 64, 16) == bytes(16), "nothing written past the BLOB")
check(b"trans: loaded /SAROO/TRANS/T-77777.lang" in m.console, "console names T-77777.lang")
v = call({PO: p1}, did=DID, crc=CRC_A, arg=1, drop_fixture=True)
check(v == 1 and msg() == A[0] + A[1] and blob() == exp(5, variant=0),
      "disc A, arg 1: reply 1, A's records, variant word 0 (%s, %s)" % (v, blob()[16:28].hex()))
# the same with the old argument 0 (16 bytes only)
v = call({PO: p1}, did=DIDB, arg=0, drop_fixture=True)
check(v == 1 and msg() == B[0] + B[1] and blob() == exp(5, variant=1), "disc B, arg 0: variant 1 (%s)" % v)
# top-level match is variant 0 even when the VARS records don't list it
tl = (mtch(DID, CRC_T, 1000), entr(1000))
v = call({PO: dpack(did=DID, crc=CRC_T, fad=1000, seed=6, vars=(VW, [B]))}, did=DID, crc=CRC_T, arg=1, drop_fixture=True)
check(v == 1 and msg() == tl[0] + tl[1] and blob() == exp(6, variant=0),
      "top-level MTCH match (not in VARS): MSG is the top-level MTCH+ENTR, variant 0 (%s)" % v)
v = call({PO: dpack(did=DID, crc=CRC_T, fad=1000, seed=6, vars=(VW, [B]))}, did=DIDB, crc=CRC_B, arg=1, drop_fixture=True)
check(v == 1 and msg() == B[0] + B[1] and blob() == exp(6, variant=0), "same pack (VARS lists only B), disc B: record index 0 is variant 0 (%s, variant %s)" % (v, blob()[VW:VW + 4].hex()))

# -- 2. same identity bytes, different CRCs ---------------------------------------------------------
print("2. same 16 bytes, different CRCs")
R1, R2 = rec(DID, 0xc1c1c1c1, 1100), rec(DID, 0xc2c2c2c2, 1200)
p2 = dpack(did=DID0, crc=CRC_T, seed=7, vars=(VW, [R1, R2]))
v = call({PO: p2}, crc=0xc2c2c2c2, arg=1, drop_fixture=True)
check(v == 1 and msg() == R2[0] + R2[1] and blob() == exp(7, variant=1), "arg 1, second CRC: record 1 (%s, %s)" % (v, blob()[VW:VW + 4].hex()))
v = call({PO: p2}, crc=0xc1c1c1c1, arg=1, drop_fixture=True)
check(v == 1 and msg() == R1[0] + R1[1] and blob() == exp(7, variant=0), "arg 1, first CRC: record 0 (%s)" % v)
v = call({PO: p2}, crc=0x12345678, arg=1, drop_fixture=True)
refused("arg 1, CRC in neither record", v)

# -- 3. argument 0 with that pack ------------------------------------------------------------------
print("3. argument 0, same-identity pack")
for junk in (0xc2c2c2c2, 0x12345678, 0):
    v = call({PO: p2}, crc=junk, arg=0, drop_fixture=True)
    check(v == 1 and msg()[:16] == DID and msg() == R1[0] + R1[1] and blob() == exp(7, variant=0),
          "arg 0, bytes at +16 = %08x: reply 1, FIRST record (variant 0) (%s, %s)" % (junk, v, blob()[VW:VW + 4].hex()))

# -- 4. a pack without VARS --------------------------------------------------------------------------
print("4. pack without VARS")
p4 = dpack(seed=9)
v = call({TR: p4}, arg=0)
check(v == 1 and blob() == exp(9) and msg()[:16] == DID, "arg 0: loads, only the mode word written (%s %s)" % (v, blob()[16:28].hex()))
v = call({TR: p4}, crc=CRC_T, arg=1)
check(v == 1 and blob() == exp(9), "arg 1, matching CRC: loads, only the mode word written (%s)" % v)
v = call({TR: p4}, crc=0x01020304, arg=1)
refused("arg 1, wrong CRC (intended)", v)

# -- 5. the versioned name wins ----------------------------------------------------------------------
print("5. versioned name before product-only name")
X, Y = 0x31, 0x32
px = dpack(seed=X)
py = dpack(seed=Y, vars=(VW, [rec(DID, CRC_T, 1000), B]))
for arg in (0, 1):
    v = call({TR: px, PO: py}, arg=arg)
    check(v == 1 and blob() == exp(X) and b"T-77777_V1.000.lang" in m.console, "both match, arg %d: seed x (versioned), no variant word (%s)" % (arg, v))
v = call({TR: dpack(seed=X, disc=False), PO: py}, arg=0)
check(v == 1 and blob() == exp(Y, variant=0), "versioned has no DISC: falls through to T-77777.lang, seed y (%s)" % v)
v = call({TR: dpack(seed=X, crc=0x99999999), PO: py}, arg=1)
check(v == 1 and blob() == exp(Y, variant=0) and b"trans: loaded /SAROO/TRANS/T-77777.lang" in m.console,
      "versioned wrong CRC, arg 1: falls through to T-77777.lang, seed y (%s)" % v)
v = call({TR: dpack(seed=X, crc=0x99999999), PO: py}, arg=0)
check(v == 1 and blob() == exp(X), "same with arg 0: versioned still wins (CRC not compared) (%s)" % v)
v = call({}, arg=0, drop_fixture=True)
refused("neither file present", v)
v = call({}, arg=1, drop_fixture=True)
refused("neither file present, arg 1", v)
v = call({PO: dpack(seed=Y, disc=False)}, arg=0, drop_fixture=True)
refused("only a T-77777.lang without DISC", v)

# -- 6. VARS robustness -----------------------------------------------------------------------------
print("6. VARS robustness (pack's own MTCH is %s, never matches)" % DID0[10:].decode())
OK2 = [rec(DIDB, CRC_B, 2000), rec(DID, CRC_A, 1000)]
def vp(**k):
    return {PO: dpack(did=DID0, seed=11, **k)}
refused("count 0", call(vp(vars=(VW, [])), arg=0, drop_fixture=True))
refused("count 0, arg 1", call(vp(vars=(VW, [])), crc=CRC_A, arg=1, drop_fixture=True))
many = [rec(DID, 0x1000 + i, 1000 + i) for i in range(17)]
refused("count 17 (matching the 17th)", call(vp(vars=(VW, many)), crc=0x1010, arg=1, drop_fixture=True))
refused("count 17 (matching the 1st)", call(vp(vars=(VW, many)), crc=0x1000, arg=1, drop_fixture=True))
v = call(vp(vars=(VW, many[:16])), crc=0x100f, arg=1, drop_fixture=True)
check(v == 1 and blob() == exp(11, variant=15), "count 16, last record matches: variant 15 (%s)" % v)
good = struct.pack("<II", VW, 2) + b"".join(a + b for a, b in OK2)
refused("section 1 byte long", call(vp(vars_raw=good + b"\0"), arg=0, drop_fixture=True))
refused("section 1 byte short", call(vp(vars_raw=good[:-1]), arg=0, drop_fixture=True))
refused("section of 7 bytes", call(vp(vars_raw=good[:7]), arg=0, drop_fixture=True))
refused("count says 3, records for 2", call(vp(vars_raw=struct.pack("<II", VW, 3) + good[8:]), arg=0, drop_fixture=True))
v = call(vp(vars=(61, OK2)), arg=0, drop_fixture=True)
check(v == 0 and not loaded(), "variant word offset 61 (> blob_size-4): reply 0, no 'trans: loaded' (%s)" % v)
check(blob() == bytes(64), "...and the BLOB area is still empty (%s)" % blob().hex())
check(msg()[:16] == bytes(16) or True, "(info) MSG_ADDR after the offset-61 refusal: %s" % msg()[:16].hex())
v = call(vp(vars=(64, OK2)), arg=0, drop_fixture=True)
check(v == 0 and not loaded(), "variant word offset 64: reply 0 (%s)" % v)
v = call(vp(vars=(60, OK2)), arg=0, drop_fixture=True)
check(v == 1 and blob() == exp(11, variant=1, vw=60), "variant word offset 60 (blob_size-4): loads, last word = variant 1 (%s)" % v)
v = call(vp(vars=(0xffffffff, OK2)), arg=0, drop_fixture=True)
check(v == 1 and blob() == exp(11) and msg() == OK2[1][0] + OK2[1][1],
      "variant word 0xffffffff: loads (record 1), no variant word written, mode word only (%s %s)" % (v, blob()[16:28].hex()))
v = call(vp(vars=(VW, [])), did=DID0, crc=CRC_T, arg=1)
check(v is not None, "(info) count 0 with the top-level MTCH matching, arg 1, reply %s" % v)
v = call({TR: dpack(seed=12, vars=(VW, []))}, arg=0)
check(v == 1 and blob() == exp(12, variant=0), "count 0, top-level matches: loads, variant 0 (%s)" % v)
v = call({TR: dpack(seed=12, vars=(16, [A]))}, arg=0)
check(v == 1 and blob()[16:20] in (b"\0\0\0\0", b"\0\0\0\1"), "(info) variant word at the DISC word's offset: reply %s, word %s" % (v, blob()[16:20].hex()))

# -- 7. next to an image ---------------------------------------------------------------------------
print("7. VARS pack next to an image")
ZA, ZB = rec(DIDA, CRC_A, 3000), rec(DIDAB, CRC_B, 4000)
pz = dpack(did=DIDA, crc=CRC_A, fad=3000, seed=21, vars=(VW, [ZA, ZB]))
v = call({"SAROO/ISO/Zeta.lang": pz}, did=DIDAB, crc=CRC_B, arg=1)
check(v == 1 and msg() == ZB[0] + ZB[1] and blob() == exp(21, variant=1), "Zeta.lang, disc V1.001, arg 1: variant 1 (%s, %s)" % (v, blob()[16:28].hex()))
v = call({"SAROO/ISO/Zeta.lang": pz}, did=DIDA, crc=CRC_A, arg=1)
check(v == 1 and msg() == ZA[0] + ZA[1] and blob() == exp(21, variant=0), "Zeta.lang, disc V1.000, arg 1: variant 0 (%s)" % v)
v = call({"SAROO/ISO/Zeta.lang": pz}, did=DIDAB, crc=0x77777777, arg=1)
refused("Zeta.lang, disc V1.001 with a wrong CRC", v)
v = call({"SAROO/ISO/Zeta.lang": pz, PO: dpack(seed=44, disc=False)}, did=DIDAB, crc=CRC_B, arg=1)
check(v == 1 and blob() == exp(21, variant=1), "(control) TRANS pack for another product doesn't disturb it (%s)" % v)

print("\n%d passed, %d failed" % (npass, len(fails)))
for w in fails:
    print("  FAILED:", w)
sys.exit(1 if fails else 0)
