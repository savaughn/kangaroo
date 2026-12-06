#!/usr/bin/env python3
"""VARS and VMAP packs next to SD images (trans_open's variant selection), as the menu drives them:
two pressings of one game, the same pack file beside each (or in /SAROO/TRANS for both), MC_MOUNT,
MC_PACK, MC_BOOT, then the BIOS's CD block reads of the served sectors and TOC. Also the verify
markers, the picker listing, plain packs, and a few MC_PACK_DISC cases that the SD change touched.
Helpers are copied from vars_test.py and fwtest.py (which run everything at import).
Usage: vmap_test.py MCUAPP.bin [fw.img]
"""
import os
import struct
import sys
import zlib

from stm32h7 import Machine

MC_HELLO, MC_LIST, MC_MOUNT, MC_BOOT = 0x0102, 0x0103, 0x0104, 0x0105
MC_PACK = 0x010C
MC_TPICK_LIST = 0x010D
MC_PACK_DISC = 0x0115
MOUNT_PACK, MOUNT_VERIFY = 0x0800, 0x0100
TP_ADJ, TP_SD = 1, 3
CMOK, DRDY, CSCT, BFUL, PEND = 0x1, 0x2, 0x4, 0x8, 0x10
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


def ms():
    return m.us() / 1000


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


def cdc(cr, timeout=500):
    f.saturn_command(cr)
    ok = run_until(lambda: f.hirq & CMOK, timeout)
    r = f.saturn_read_resp()
    if not ok:
        check(False, "CD block command %04x got CMOK" % cr[0])
    return r


def status():
    r = cdc([0, 0, 0, 0])
    return (r[0] >> 8) & 0x0F, ((r[2] & 0xFF) << 16) | r[3]


def wait_hirq(bit, timeout):
    return run_until(lambda: f.hirq & bit, timeout)


def read_fifo(nwords, timeout=2000):
    out = []
    end = m.us() + timeout * 1000
    while len(out) < nwords and m.us() < end:
        if f.fifo:
            out += f.saturn_read_fifo(min(64, nwords - len(out)))
        else:
            run_until(lambda: bool(f.fifo), 5)
    return out


def wbytes(w):
    return b"".join(struct.pack("<H", x) for x in w)


def be32(b, o):
    return struct.unpack_from(">I", b, o)[0]


def play_fad(start, count, mode=0):
    s, e = 0x800000 | start, 0x800000 | count
    return [0x1000 | (s >> 16), s & 0xFFFF, (mode << 8) | (e >> 16), e & 0xFFFF]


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
# The pressings, as images on the card
import hashlib


def blk(tag, n):
    return hashlib.shake_256(tag.encode()).digest(n)


PROD = "T-55555"
ENT = bytes(range(1, 13))
NSEC = 64                              # sectors per image: FADs 150..213, track 1 stores them all
STORE_END = 150 + NSEC                 # the first appended (XTND) FAD
STUB = bytes([0xd0, 0x01, 0x40, 0x2b, 0x00, 0x09, 0x00, 0x09, 0x02, 0x80, 0x00, 0x00])
REPL = blk("replacement", 12288)       # six replacement sectors, shared by every variant


def ip_header(ver):
    h = (b"SEGA SEGASATURN " b"SEGA ENTERPRISES" + PROD.ljust(10).encode() + ver.encode() +
         b"20261031" b"CD-1/1  " b"J               " b"J               " + b"VMAP TEST".ljust(112))
    return h + bytes(2048 - len(h))


def pressing(ver, tag, ip_tag, fsec):
    """One pressing: IP area (sector 0 carries the version, the rest is ip_tag's), fill sectors from tag,
    sectors 50..53 common to every pressing, a 2-sector first-read file at sector fsec whose second sector
    holds the 12 entry bytes at offset 100."""
    secs = [blk("%s-fill-%d" % (tag, i), 2048) for i in range(NSEC)]
    secs[0] = ip_header(ver)
    for i in range(1, 16):
        secs[i] = blk("%s-ip-%d" % (ip_tag, i), 2048)
    for i in range(50, 54):
        secs[i] = blk("common-%d" % i, 2048)
    first = bytearray(blk("%s-first" % tag, 4096))
    first[2048 + 100:2048 + 112] = ENT
    secs[fsec], secs[fsec + 1] = bytes(first[:2048]), bytes(first[2048:])
    img = b"".join(secs)
    d = dict(img=img, ver=ver, id=(PROD.ljust(10) + ver).encode(), fsec=fsec, first_fad=150 + fsec,
             entry_fad=150 + fsec + 1, ipcrc=zlib.crc32(img[:16 * 2048]), firstcrc=zlib.crc32(bytes(first)))
    d["mtch"] = d["id"] + struct.pack("<IIII", d["ipcrc"], d["firstcrc"], d["first_fad"], 4096)
    d["entr"] = struct.pack("<IHHI", d["entry_fad"], 100, 0, 0x06004000) + ENT
    return d


def sec(d, fad, n=1):
    return d["img"][(fad - 150) * 2048:(fad - 150 + n) * 2048]


A = pressing("V1.000", "A", "A", 20)
B = pressing("V1.001", "B", "B", 24)
C = pressing("V1.000", "A", "C", 20)       # A with other IP sectors: the same product and version, another IP CRC
D = pressing("V1.002", "D", "D", 22)       # a version the pack doesn't list
E = pressing("V1.001", "E", "B", 24)       # B's IP (same IP CRC), another first-read file
IMAGES = {"P1": A, "P2": B, "P3": C, "P4": D, "P5": E, "GA": A, "GB": B}
LANG = {"P1": "SAROO/ISO/P1/P1.lang", "P2": "SAROO/ISO/P2/P2.lang", "P3": "SAROO/ISO/P3/P3.lang",
        "P4": "SAROO/ISO/P4/P4.lang", "P5": "SAROO/ISO/P5/P5.lang"}
SHARED = "SAROO/TRANS/shared.lang"         # GA and GB (saved choice "shared.lang") both load this one path
SHARED_PATH = "/" + SHARED
assert len({d["ipcrc"] for d in (A, B, C, D, E)}) == 4 and B["ipcrc"] == E["ipcrc"] and A["ipcrc"] != C["ipcrc"]
VW = 24                                # the variant word's offset in the 64-byte BLOB
VMODE = (0, 1)


def zcrc(n):
    return zlib.crc32(bytes(2048 * n))


def cue_for(name):
    return ('FILE "%s.iso" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n'
            'FILE "%s.bin" BINARY\n  TRACK 02 AUDIO\n    INDEX 00 00:00:00\n    INDEX 01 00:02:00\n' % (name, name)).encode()


base = open(SD_IMAGE, "rb").read()


def build_card():
    fat = Fat(bytearray(base))
    audio = bytes(2352 * 155)
    for folder, who in (("P1", "P1"), ("P2", "P2"), ("P3", "P3"), ("P4", "P4"), ("P5", "P5"), ("GA", "GA"), ("GB", "GB")):
        n = folder.lower()
        fat.put("SAROO/ISO/%s/%s.cue" % (folder, n), cue_for(n))
        fat.put("SAROO/ISO/%s/%s.iso" % (folder, n), IMAGES[who]["img"])
        fat.put("SAROO/ISO/%s/%s.bin" % (folder, n), audio)
    # GA and GB choose the pack by bare name: /SAROO/TRANS/shared.lang, one path for both pressings.
    fat.put("SAROO/trans.txt", b"GA/GA.CUE = shared.lang\nGB/GB.CUE = shared.lang\n")
    return fat.img


card0 = build_card()


def card(pack=None, files=None):
    """The card with pack (bytes) beside every adjacent image and as the shared pack; files adds more."""
    fat = Fat(bytearray(card0))
    if pack is not None:
        for p_ in list(LANG.values()) + [SHARED]:
            fat.put(p_, pack)
    for p_, d_ in (files or {}).items():
        fat.put(p_, d_)
    return fat.img


# ---------------------------------------------------------------------------------------------
# Pack builders (by hand)
def container(secs, version=2):
    """secs: (tag, bytes) or (tag, callable(file offset) -> bytes). A callable section (FMAP) starts at a
    multiple of 512, so its data offsets are 512-aligned when relative to a multiple of 512."""
    n = len(secs)
    off = 12 + 12 * n
    rows, body = [], b""
    for tag, d in secs:
        if callable(d):
            pad = -off % 512
            body += bytes(pad)
            off += pad
            d = d(off)
        rows.append(tag + struct.pack("<II", off, len(d)))
        body += d
        off += len(d)
    return b"SRTR" + struct.pack("<HHI", version, n, off) + b"".join(rows) + body


def blobsec(seed=5, n=64):
    return struct.pack("<II", 0x02800000, n) + pattern(n, seed)


def vars_sec(recs, word=VW):
    return struct.pack("<II", word, len(recs)) + b"".join(r["mtch"] + r["entr"] for r in recs)


def runs_bytes(runs, D, d_adj=0):
    return b"".join(struct.pack("<IIIII", fad, cnt, D + d_adj + rel, src, new) for fad, cnt, rel, src, new in runs)


def fmap_vmap(tables, data=REPL, tab_off=None, D=None, d_adj=0):
    """FMAP payload for VMAP: each table (a list of (fad, count, data rel, source crc, new crc)) at tab_off,
    the shared data at D (+ d_adj, which also moves every record's data_off). -> (callable(off), table offsets)."""
    if tab_off is None:
        tab_off, o = [], 0
        for t in tables:
            tab_off.append(o)
            o += 20 * len(t)
    if D is None:
        D = -(-max(o + 20 * len(t) for o, t in zip(tab_off, tables)) // 512) * 512

    def build(off):
        assert (off + D) % 512 == 0
        size = max(D + d_adj + len(data), max(o + 20 * len(t) for o, t in zip(tab_off, tables)))
        buf = bytearray(size)
        for o, t in zip(tab_off, tables):
            buf[o:o + 20 * len(t)] = runs_bytes(t, D, d_adj)
        buf[D + d_adj:D + d_adj + len(data)] = data
        return bytes(buf)
    return build, tab_off


def fmap_plain(runs, data=REPL, d_adj=0, D=512):
    def build(off):
        assert (off + D) % 512 == 0
        head = struct.pack("<I", len(runs)) + runs_bytes(runs, D, d_adj)
        return head.ljust(D + d_adj, b"\0") + data
    return build


def srcs():
    """Source CRCs of each variant's runs."""
    return dict(
        a=zlib.crc32(sec(A, 180, 4)),
        b1=zlib.crc32(sec(B, 190, 2)), b2=zlib.crc32(sec(B, 194, 2)),
        c=zlib.crc32(sec(A, 200, 2)))                       # the common sectors 200,201 (50,51)


S = srcs()
assert sec(A, 200, 2) == sec(B, 200, 2)


def runs_v0():
    return [(180, 4, 0, S["a"], zlib.crc32(REPL[:8192]))]


def runs_v1(xt=False):
    r = [(190, 2, 0, S["b1"], zlib.crc32(REPL[:4096])), (194, 2, 4096, S["b2"], zlib.crc32(REPL[4096:8192]))]
    if xt:
        r.append((STORE_END, 2, 8192, zcrc(2), zlib.crc32(REPL[8192:12288])))
    return r


def vm_pack(xts=(0, 0), tables=None, v0=None, v1=None, vmap_edit=None, vars_on=True, fmap_on=True, vmap_on=True,
            xtnd_sec=None, d_adj=0, D=None, tab_off=None, recs=(A, B), own=A, vword=VW, seed=5, drop_vmap_vars_n=None):
    """A version 2 pack: VARS (A, B), FMAP with one run table per variant, VMAP, optionally an XTND section."""
    tables = tables or [runs_v0(), runs_v1(xts[1] > 0)]
    fm, tabo = fmap_vmap(tables, d_adj=d_adj, D=D, tab_off=tab_off)
    vm = b"".join(struct.pack("<III", tabo[i], len(tables[i]), xts[i]) for i in range(2))
    if v0:
        vm = struct.pack("<III", *v0) + vm[12:]
    if v1:
        vm = vm[:12] + struct.pack("<III", *v1)
    if vmap_edit:
        vm = vmap_edit(vm)
    secs = [(b"MTCH", own["mtch"]), (b"ENTR", own["entr"]), (b"BLOB", blobsec(seed))]
    if vars_on:
        secs.append((b"VARS", vars_sec(recs, vword)))
    if fmap_on:
        secs.append((b"FMAP", fm))
    if vmap_on:
        secs.append((b"VMAP", vm))
    if xtnd_sec is not None:
        secs.append((b"XTND", struct.pack("<I", xtnd_sec)))
    return container(secs)


def plain_pack(runs=None, vars_on=True, vword=VW, xtnd_sec=None, seed=5, own=A, recs=(A, B), vers=2):
    runs = runs if runs is not None else [(200, 2, 0, S["c"], zlib.crc32(REPL[:4096]))]
    secs = [(b"MTCH", own["mtch"]), (b"ENTR", own["entr"]), (b"BLOB", blobsec(seed))]
    if vars_on:
        secs.append((b"VARS", vars_sec(recs, vword)))
    secs.append((b"FMAP", fmap_plain(runs)))
    if xtnd_sec is not None:
        secs.append((b"XTND", struct.pack("<I", xtnd_sec)))
    return container(secs, vers)


def file_pack(own=A):
    """A version 1 pack with FILE (one replaced sector at FAD 200)."""
    data = REPL[:2048]
    rec = struct.pack("<IIII", 200, zlib.crc32(sec(A, 200)), zlib.crc32(data), 4 + 16)
    return container([(b"MTCH", own["mtch"]), (b"ENTR", own["entr"]), (b"BLOB", blobsec(9)),
                      (b"FILE", struct.pack("<I", 1) + rec + data)], 1)


def exp_blob(seed=5, variant=None, vw=VW):
    b = bytearray(pattern(64, seed))
    if variant is not None:
        b[vw:vw + 4] = struct.pack(">I", variant)
    return bytes(b)


# ---------------------------------------------------------------------------------------------
# Driving the menu and the BIOS
def blob():
    return sdram(0x800000, 64)


def loaded_n():
    return m.console.count(b"trans: loaded")


def go(who, pack=None, files=None, sd=None, bios=True):
    """Power on, the menu's MC_HELLO / MC_LIST / MC_MOUNT / MC_PACK, then MC_BOOT. -> the MC_MOUNT answer."""
    global toc
    power_on(sd if sd is not None else card(pack, files))
    ss(MC_HELLO)
    ok, n = ss(MC_LIST)
    names = [sdram(0x80010 + i * 128, 128).split(b"\0")[0].decode() for i in range(max(n, 0))]
    assert who in names, names
    ok, v = ss(MC_MOUNT, names.index(who))
    ss(MC_PACK)
    ss(MC_BOOT, 0)
    run_for(50)
    toc = None
    if bios:
        f.saturn_clear_hirq(0xFFFF)
        t0 = ms()
        while status()[0] == 0 and ms() - t0 < 1000:
            run_for(10)
        cdc([0x0401, 0, 0, 0x040F])
        cdc([0x0200, 0, 0, 0])
        toc = wbytes(read_fifo(204))
        cdc([0x0600, 0, 0, 0])
    return v


def serve(fad, n):
    """n sectors from fad as the BIOS's CD block reads give them (2048 data bytes each)."""
    out = b""
    while n > 0:
        k = min(n, 16)
        f.saturn_clear_hirq(PEND | CSCT)
        cdc([0x48FC, 0, 0, 0])
        cdc([0x3000, 0, 0, 0])
        cdc(play_fad(fad, k))
        wait_hirq(PEND, 3000)
        ns = cdc([0x5100, 0, 0, 0])[3]
        cdc([0x6300, 0, 0, ns])
        out += wbytes(read_fifo(ns * 1024))
        cdc([0x0600, 0, 0, 0])
        fad += k
        n -= k
    return out


def patched(raw):
    r = bytearray(raw)
    r[100:112] = STUB
    return bytes(r)


def whole_disc(img, replaced, extra=0, entry=True):
    """Every sector of the image and the first `extra` appended ones, as served, against what they should
    be: the image's own bytes except the replaced ones and (entry) the entry sector's 12 patched bytes."""
    want = bytearray()
    for fad in range(150, STORE_END + extra):
        if fad in replaced:
            s = replaced[fad]
        elif fad >= STORE_END:
            s = bytes(2048)
        else:
            s = sec(img, fad)
        if entry and fad == img["entry_fad"]:
            s = patched(s)
        want += s
    got = serve(150, STORE_END + extra - 150)
    if got == bytes(want):
        return True, ""
    for i in range(0, len(want), 2048):
        if got[i:i + 2048] != bytes(want[i:i + 2048]):
            return False, "first difference at FAD %d (served %d bytes of %d)" % (150 + i // 2048, len(got), len(want))
    return False, "served %d bytes, wanted %d" % (len(got), len(want))


def rep(fad, data):
    return {fad + i: data[i * 2048:(i + 1) * 2048] for i in range(len(data) // 2048)}


R_A = rep(180, REPL[:8192])
R_B = {**rep(190, REPL[:4096]), **rep(194, REPL[4096:8192])}
R_C = rep(200, REPL[:4096])


def log_has(s):
    return s.lower().encode() in bytes(m.console).lower()


def refused(what, who, pack, replaced_if_ignored=None):
    v = go(who, pack)
    ok, why = whole_disc(IMAGES[who], {}, entry=False)
    check(loaded_n() == 0 and blob() == bytes(64) and ok and log_has("trans: ignored"),
          "%s: refused (nothing loaded %s, BLOB empty %s, every sector unmodified %s %s)" %
          (what, loaded_n() == 0, blob() == bytes(64), ok, why))
    return v


def accepted(what, who, pack, variant, replaced, seed=5, extra=0, vw=VW, runs=None, secs=None, vwrite=True):
    v = go(who, pack)
    ok, why = whole_disc(IMAGES[who], replaced, extra)
    b = exp_blob(seed, variant if vwrite else None, vw)
    line = ("trans: loaded %s" % ("/SAROO/ISO/%s/%s.lang" % (who, who.lower()))) if who in LANG else "trans: loaded " + SHARED_PATH
    good = (v & MOUNT_PACK and loaded_n() == 1 and blob() == b and ok and log_has(line) and
            (runs is None or log_has(", %d runs, %d sectors" % runs)))
    check(good, "%s: loaded (MOUNT_PACK %s, loaded %d, BLOB %s, served sectors %s %s%s)" %
          (what, bool(v & MOUNT_PACK), loaded_n(), "exact" if blob() == b else blob()[16:32].hex(), ok, why,
           "" if runs is None or log_has(", %d runs, %d sectors" % runs) else
           ", log line wrong: " + str(bytes(m.console[m.console.find(b"trans: loaded"):]).split(b"\n")[0])))
    return v


def toc_fads(t):
    """Track 1, track 2 and lead-out FADs from a TOC dump."""
    return tuple(be32(t, o) & 0xFFFFFF for o in (0, 4, 101 * 4))


# ---------------------------------------------------------------------------------------------
print("0. baseline: the images and the card")
v = go("P1", None)
check(not v & MOUNT_PACK, "no pack beside P1: no MOUNT_PACK (%#x)" % v)
ok, why = whole_disc(A, {}, entry=False)
check(ok, "P1 serves its own sectors unmodified with no pack %s" % why)
t1 = toc_fads(toc)
check(t1[0] == 150 and t1[1] > STORE_END and t1[2] > t1[1], "P1 TOC: track 1 at 150, audio after the data track, lead-out (%s)" % (t1,))
go("P2", None)
check(toc_fads(toc) == t1, "P2's TOC equals P1's without a pack")
TOC0 = t1

# -- 1. a (VARS + VMAP) -------------------------------------------------------------------------------------
print("1. VARS + VMAP pack, image = variant 0 / variant 1")
PK = vm_pack()
accepted("P1 (variant 0, adjacent p1.lang)", "P1", PK, 0, R_A, runs=(1, 4))
check(toc_fads(toc) == TOC0, "variant 0 has no XTND: TOC unchanged")
check(serve(190, 6) == sec(A, 190, 6), "(A's FADs 190..195, which variant 1 replaces, are A's own bytes)")
v = log_has("menu: pack check") and bytes(m.console[m.console.rindex(b"menu: pack check"):]).split(b"\n")[0].strip()
check(v and v.endswith(b"4 sectors replaced"), "pack check reports 4 sectors replaced for variant 0 (%s)" % v)
accepted("P2 (variant 1, adjacent p2.lang)", "P2", PK, 1, R_B, runs=(2, 4))
check(toc_fads(toc) == TOC0, "variant 1 without XTND count: TOC unchanged")
v = bytes(m.console[m.console.rindex(b"menu: pack check"):]).split(b"\n")[0].strip()
check(v.endswith(b"4 sectors replaced"), "pack check reports 4 sectors replaced for variant 1 (%s)" % v)
accepted("GA (variant 0, shared TRANS pack by saved choice)", "GA", PK, 0, R_A)
accepted("GB (variant 1, shared TRANS pack by saved choice)", "GB", PK, 1, R_B)
# FADs in different places on each variant: B's run FADs on A and A's on B are not replaced.
go("P1", PK)
check(serve(190, 2) == sec(A, 190, 2) and serve(194, 2) == sec(A, 194, 2) and serve(180, 4) == REPL[:8192],
      "P1: variant 1's FADs 190/194 are A's bytes, variant 0's 180..183 replaced")
go("P2", PK)
check(serve(180, 4) == sec(B, 180, 4) and serve(190, 2) == REPL[:4096] and serve(194, 2) == REPL[4096:8192],
      "P2: variant 0's FADs 180..183 are B's bytes, variant 1's 190/194 replaced with the shared data")
ent_b = serve(175, 1)
check(ent_b == patched(sec(B, 175)) and serve(171, 1) == sec(B, 171), "P2: entry stub at B's entry FAD 175 only (not A's 171)")
go("P1", PK)
check(serve(171, 1) == patched(sec(A, 171)) and serve(175, 1) == sec(A, 175), "P1: entry stub at A's entry FAD 171 only (not B's 175)")

# -- 2. b (VARS without VMAP, plain FMAP) --------------------------------------------------------------------
print("2. VARS without VMAP on an SD image: the plain FMAP, shared by both")
PP = plain_pack()
accepted("plain FMAP, P1", "P1", PP, 0, R_C, runs=(1, 2))
accepted("plain FMAP, P2", "P2", PP, 1, R_C, runs=(1, 2))
PPN = plain_pack(vword=0xffffffff)
accepted("variant word 0xffffffff, P1: no write", "P1", PPN, None, R_C, vwrite=False)
accepted("variant word 0xffffffff, P2: no write", "P2", PPN, None, R_C, vwrite=False)
PPV = vm_pack(vword=0xffffffff)
accepted("VMAP pack with variant word 0xffffffff, P2: no write", "P2", PPV, None, R_B, vwrite=False)
accepted("variant word at the last BLOB word (60), P2", "P2", plain_pack(vword=60), 1, R_C, vw=60)
refused("variant word offset 61 (past blob_size-4)", "P2", plain_pack(vword=61))
refused("variant word offset 64", "P1", plain_pack(vword=64))
refused("VARS count 0 (P2 isn't the pack's own MTCH)", "P2", plain_pack(recs=()))
accepted("VARS count 0, P1 is the pack's own MTCH: variant 0", "P1", plain_pack(recs=()), 0, R_C)

# -- 3. c (no matching record) -------------------------------------------------------------------------------
print("3. an image that matches no record")
for who, why in (("P3", "A's version, another IP CRC"), ("P4", "V1.002"), ("P5", "B's IP CRC, another first-read file")):
    refused("VMAP pack, %s (%s)" % (who, why), who, PK)
    refused("plain VARS pack, %s (%s)" % (who, why), who, PP)
v = go("P3", PK)
check(not log_has("trans: loaded") and sdram(0x800000, 64) == bytes(64), "(P3 ignored, BLOB still empty)")


# -- 4. d (malformed VMAP) ---------------------------------------------------------------------------------
print("4. malformed VMAP: P2 selects variant 1, P1 variant 0")
FMAP_LEN = 512 + len(REPL)


def bad_src(runs, k=0):
    r = list(runs)
    r[k] = r[k][:3] + (r[k][3] ^ 1,) + r[k][4:]
    return r


def bad_new(runs, k=0):
    r = list(runs)
    r[k] = r[k][:4] + (r[k][4] ^ 1,)
    return r


# (name, pack, P1 loads?, P2 loads?)
CASES = [
    ("VMAP 1 byte long", vm_pack(vmap_edit=lambda v: v + b"\0"), 0, 0),
    ("VMAP one record short (12 bytes for 2 variants)", vm_pack(vmap_edit=lambda v: v[:12]), 0, 0),
    ("VMAP 3 records for 2 variants", vm_pack(vmap_edit=lambda v: v + bytes(12)), 0, 0),
    ("VMAP 11 bytes", vm_pack(vmap_edit=lambda v: v[:11]), 0, 0),
    ("VMAP without VARS", vm_pack(vars_on=False), 0, 0),
    ("VMAP without FMAP (counts 1)", vm_pack(fmap_on=False), 0, 0),
    ("VMAP in a version 1 pack", None, 0, 0),
    ("variant 1 table offset = FMAP length", vm_pack(v1=(FMAP_LEN, 2, 0)), 1, 0),
    ("variant 1 table offset past FMAP", vm_pack(v1=(FMAP_LEN + 4096, 2, 0)), 1, 0),
    ("variant 1 table offset 0xfffffff0", vm_pack(v1=(0xfffffff0, 2, 0)), 1, 0),
    ("variant 1 table runs off the end of FMAP (offset len-20, count 2)", vm_pack(v1=(FMAP_LEN - 20, 2, 0)), 1, 0),
    ("variant 1 table fits at the end but data_off < its end (offset len-20, count 1)", vm_pack(v1=(FMAP_LEN - 20, 1, 0)), 1, 0),
    ("variant 1 run count 0", vm_pack(v1=(20, 0, 0)), 1, 0),
    ("variant 1 run count 513", vm_pack(tables=[runs_v0(), runs_v1() + [(1000 + i, 1, 0, 0, 0) for i in range(511)]]), 1, 0),
    ("variant 0 run count 0", vm_pack(v0=(0, 0, 0)), 0, 1),
    ("variant 1 data_off inside its own table (table after the data)", vm_pack(tab_off=[0, 512 + len(REPL)], D=512), 1, 0),
    ("every data_off misaligned (+4)", vm_pack(d_adj=4), 0, 0),
    ("variant 1 source CRC wrong", vm_pack(tables=[runs_v0(), bad_src(runs_v1())]), 1, 0),
    ("variant 1 second run's source CRC wrong", vm_pack(tables=[runs_v0(), bad_src(runs_v1(), 1)]), 1, 0),
    ("variant 0 source CRC wrong", vm_pack(tables=[bad_src(runs_v0()), runs_v1()]), 0, 1),
    ("variant 1 replacement CRC wrong", vm_pack(tables=[runs_v0(), bad_new(runs_v1())]), 1, 0),
    ("variant 1 run over its own entry FAD 175",
     vm_pack(tables=[runs_v0(), [(174, 2, 0, zlib.crc32(sec(B, 174, 2)), zlib.crc32(REPL[:4096]))]]), 1, 0),
    ("variant 0 run over its own entry FAD 171",
     vm_pack(tables=[[(170, 2, 0, zlib.crc32(sec(A, 170, 2)), zlib.crc32(REPL[:4096]))], runs_v1()]), 0, 1),
    ("variant 1 XTND count 0x40001", vm_pack(xts=(0, 0x40001)), 1, 0),
    ("variant 0 XTND count 0x40001", vm_pack(xts=(0x40001, 0)), 0, 1),
]
CASES[6] = ("VMAP in a version 1 pack", container([(b"MTCH", A["mtch"]), (b"ENTR", A["entr"]), (b"BLOB", blobsec(5)),
                                                   (b"VARS", vars_sec((A, B))), (b"VMAP", struct.pack("<III", 0, 1, 0) * 2)], 1), 0, 0)
# a variant's run that covers the OTHER variant's entry FAD is fine: the entry rule is the selected variant's
OTHER_ENTRY = [
    ("variant 1 run covers A's entry FAD 171 (not B's)", vm_pack(tables=[runs_v0(), [(170, 2, 0, zlib.crc32(sec(B, 170, 2)), zlib.crc32(REPL[:4096]))]]),
     (R_A, rep(170, REPL[:4096]))),
]
for name, pk, l0, l1 in CASES:
    if l0:
        accepted("%s: P1 (variant 0, not selected 1 / unaffected)" % name, "P1", pk, 0, R_A)
    else:
        refused("%s: P1" % name, "P1", pk)
    if l1:
        accepted("%s: P2 (variant 1, variant 0's table unaffected)" % name, "P2", pk, 1, R_B)
    else:
        refused("%s: P2" % name, "P2", pk)
for name, pk, (ra, rb) in OTHER_ENTRY:
    accepted(name + ": P2 loads, run served", "P2", pk, 1, rb)
    accepted(name + ": P1 loads", "P1", pk, 0, ra)
# a variant 0 table that covers B's entry FAD 175: refused? it's A's table, A selected: 175 is plain filler there
accepted("variant 0 run covers B's entry FAD 175 (not A's): P1 loads, run served",
         "P1", vm_pack(tables=[[(174, 2, 0, zlib.crc32(sec(A, 174, 2)), zlib.crc32(REPL[:4096]))], runs_v1()]),
         0, rep(174, REPL[:4096]))

# -- 5. e (per-variant XTND) ---------------------------------------------------------------------------------
print("5. XTND per variant")
APP1 = rep(STORE_END, REPL[8192:12288])
PKX = vm_pack(xts=(0, 8))
accepted("xts (0, 8), P2: appended run served", "P2", PKX, 1, {**R_B, **APP1}, extra=8, runs=(3, 6))
t = toc_fads(toc)
check(t == (TOC0[0], TOC0[1] + 8, TOC0[2] + 8), "P2 TOC: track 2 and the lead-out are 8 sectors later (%s vs %s)" % (t, TOC0))
check(serve(STORE_END, 2) == REPL[8192:12288] and serve(STORE_END + 2, 6) == bytes(6 * 2048),
      "P2: FADs 214,215 hold the run's data, 216..221 are zero data sectors")
go("P2", PKX)
check(b"\x00" * 0 == b"" and serve(STORE_END - 1, 1) == sec(B, STORE_END - 1), "P2: the last stored sector is B's own")
accepted("xts (0, 8), P1: no appended sectors", "P1", PKX, 0, R_A, runs=(1, 4))
check(toc_fads(toc) == TOC0, "P1 TOC unchanged by variant 1's XTND count")
PKY = vm_pack(xts=(4, 8))
accepted("xts (4, 8), P1", "P1", PKY, 0, R_A, extra=4)
check(toc_fads(toc) == (TOC0[0], TOC0[1] + 4, TOC0[2] + 4), "P1 TOC shifted by its own count 4 (%s)" % (toc_fads(toc),))
accepted("xts (4, 8), P2", "P2", PKY, 1, {**R_B, **APP1}, extra=8)
check(toc_fads(toc) == (TOC0[0], TOC0[1] + 8, TOC0[2] + 8), "P2 TOC shifted by its own count 8 (%s)" % (toc_fads(toc),))
PKZ = vm_pack(xts=(0, 0), xtnd_sec=8)
accepted("VMAP counts 0 with an XTND section of 8: the section is not used, P1", "P1", PKZ, 0, R_A)
check(toc_fads(toc) == TOC0, "P1 TOC unshifted (%s)" % (toc_fads(toc),))
accepted("same, P2", "P2", PKZ, 1, R_B)
check(toc_fads(toc) == TOC0, "P2 TOC unshifted (%s)" % (toc_fads(toc),))
PKW = vm_pack(xts=(0, 8), xtnd_sec=3)
accepted("VMAP count 8 with an XTND section of 3: VMAP's count is used, P2", "P2", PKW, 1, {**R_B, **APP1}, extra=8)
check(toc_fads(toc)[2] == TOC0[2] + 8, "P2 TOC lead-out +8 (%s)" % (toc_fads(toc),))
# no VMAP: both variants use the XTND section
PXP = plain_pack(xtnd_sec=8, runs=[(STORE_END, 2, 0, zcrc(2), zlib.crc32(REPL[:4096]))])
for who, var in (("P1", 0), ("P2", 1)):
    accepted("plain FMAP + XTND 8 (no VMAP), %s: appended run served" % who, who, PXP, var, rep(STORE_END, REPL[:4096]), extra=8)
    check(toc_fads(toc) == (TOC0[0], TOC0[1] + 8, TOC0[2] + 8), "%s TOC shifted by the XTND section's 8 (%s)" % (who, toc_fads(toc)))
refused("plain FMAP + XTND section of 8 bytes: P2 with a bad length", "P2", container(
    [(b"MTCH", A["mtch"]), (b"ENTR", A["entr"]), (b"BLOB", blobsec(5)), (b"VARS", vars_sec((A, B))),
     (b"FMAP", fmap_plain([(200, 2, 0, S["c"], zlib.crc32(REPL[:4096]))])), (b"XTND", bytes(8))]))
# 512 runs, the table limit, in variant 1's appended sectors
R512 = [(STORE_END + 2 * k, 1, 0, zcrc(1), zlib.crc32(REPL[:2048])) for k in range(512)]
want512 = {STORE_END + 2 * k: REPL[:2048] for k in range(512)}
accepted("variant 1 with 512 runs (XTND 1024)", "P2", vm_pack(tables=[runs_v0(), R512], xts=(0, 1024)), 1, {**want512}, extra=1024, runs=(512, 512))

# -- 6. f (verify markers) -------------------------------------------------------------------------------------
print("6. verify markers keyed by pack path and the image's IP CRC")


def markers(sd):
    fat = Fat(bytearray(sd))
    c, _ = fat.walk("SAROO/trans-verified/x")
    names = set()
    if c is None:
        return names
    for cl in fat.chain(c):
        for o in range(0, fat.cs, 32):
            e = fat.off(cl) + o
            if fat.img[e] == 0:
                return names
            if fat.img[e] != 0xE5 and fat.img[e + 11] not in (0x0F, 0x08) and not fat.img[e + 11] & 0x10:
                n = bytes(fat.img[e:e + 8]).decode().strip().lower() + "." + bytes(fat.img[e + 8:e + 11]).decode().strip().lower()
                names.add(n)
    return names


def session(whos, pack, sd=None):
    """One power-on, each of whos mounted and loaded in turn (the menu's HELLO / MOUNT / PACK). -> the mount answers."""
    power_on(sd if sd is not None else card(pack))
    vs = []
    for who in whos:
        ss(MC_HELLO)
        ok, n = ss(MC_LIST)
        names = [sdram(0x80010 + i * 128, 128).split(b"\0")[0].decode() for i in range(max(n, 0))]
        ok, v = ss(MC_MOUNT, names.index(who))
        vs.append(v)
        ss(MC_PACK)
        run_for(50)
    return vs


def key(k):
    return "%08x.ok" % ((zlib.crc32(SHARED_PATH.encode()) + (A, B)[k]["ipcrc"]) & 0xffffffff)


vs = session(["GA", "GB"], PK)
blobs = blob()
check(loaded_n() == 2 and blobs == exp_blob(5, 1), "GA then GB load in one session (loaded %d, BLOB variant word %s)" % (loaded_n(), blobs[VW:VW + 4].hex()))
mk = markers(m.sd)
check(mk == {key(0), key(1)}, "two markers, crc32(pack path) + the image's IP CRC: %s (wanted %s)" % (sorted(mk), sorted([key(0), key(1)])))
sd_both = bytes(m.sd)
vs = session(["GA"], PK)
sd_a = bytes(m.sd)
check(markers(sd_a) == {key(0)}, "a variant 0 load alone writes only the variant 0 marker %s" % sorted(markers(sd_a)))
vs = session(["GB"], PK)
sd_b = bytes(m.sd)
check(markers(sd_b) == {key(1)}, "a variant 1 load alone writes only the variant 1 marker %s" % sorted(markers(sd_b)))
# a plain (no VARS) pack is keyed the same way
vs = session(["P1"], plain_pack(vars_on=False))
check(markers(m.sd) == {"%08x.ok" % ((zlib.crc32(b"/SAROO/ISO/P1/P1.lang") + A["ipcrc"]) & 0xffffffff)}, "a pack without VARS: crc32(path) + IP CRC %s" % sorted(markers(m.sd)))

# The cache is honoured per variant: GB's replaced FADs are damaged on the card, the marker (if its own) skips the
# source CRC check; with only variant 0's marker the full check runs and refuses.
Bbad = bytearray(B["img"])
Bbad[40 * 2048 + 5] ^= 0xff                      # FAD 190, in variant 1's run
def with_gb(sd, img):
    fat = Fat(bytearray(sd))
    fat.put("SAROO/ISO/GB/gb.iso", bytes(img))
    return fat.img
vs = session(["GB"], None, sd=with_gb(sd_b, Bbad))
check(loaded_n() == 1, "GB damaged at FAD 190, variant 1's marker present: the cache skips the run check, loads (loaded %d)" % loaded_n())
vs = session(["GB"], None, sd=with_gb(sd_a, Bbad))
check(loaded_n() == 0 and blob() == bytes(64), "same, with only variant 0's marker: no cache hit for variant 1, the run check refuses (loaded %d)" % loaded_n())
vs = session(["GB"], None, sd=with_gb(sd_both, Bbad))
check(loaded_n() == 1, "same, with both markers: loads (loaded %d)" % loaded_n())
vs = session(["GA"], None, sd=with_gb(sd_b, B["img"]))
check(loaded_n() == 1, "(control) variant 0 with only variant 1's marker loads by the full check (loaded %d)" % loaded_n())
# MOUNT_VERIFY follows the marker of the variant that will load
vs = session(["GB"], None, sd=sd_a)
check(bool(vs[0] & MOUNT_VERIFY), "GB mounted with only variant 0 verified: MOUNT_VERIFY set, it is not verified (%#x)" % vs[0])
vs = session(["GA"], None, sd=sd_b)
check(bool(vs[0] & MOUNT_VERIFY), "GA mounted with only variant 1 verified: MOUNT_VERIFY set (%#x)" % vs[0])
vs = session(["GB"], None, sd=sd_b)
check(not vs[0] & MOUNT_VERIFY, "GB mounted with variant 1 verified: no MOUNT_VERIFY (%#x)" % vs[0])
vs = session(["GA"], None, sd=sd_a)
check(not vs[0] & MOUNT_VERIFY, "GA mounted with variant 0 verified: no MOUNT_VERIFY (%#x)" % vs[0])
vs = session(["GA", "GB", "GA", "GB"], None, sd=sd_both)
check(not any(v & MOUNT_VERIFY for v in vs), "both verified: no MOUNT_VERIFY on any of GA, GB, GA, GB (%s)" % [hex(v) for v in vs])

# -- 7. g (picker listing) -----------------------------------------------------------------------------------
print("7. picker listing")


def tp_list(who, sd):
    power_on(sd)
    ss(MC_HELLO)
    ok, n = ss(MC_LIST)
    names = [sdram(0x80010 + i * 128, 128).split(b"\0")[0].decode() for i in range(max(n, 0))]
    ok, v = ss(MC_TPICK_LIST, names.index(who))
    b = sdram(0xA2000, 0x140 + 16 * 64)
    z = lambda o, n: b[o:o + n].split(b"\0")[0].decode()
    packs = [(b[0x140 + i * 64], z(0x141 + i * 64, 63).lower()) for i in range(b[0])]
    return v, dict(n=b[0], cur=b[2], stale=b[3], id=z(0x10, 16), ver=z(0x20, 8), packs=packs, names=names)


for pk_name, pk, l0, l1 in (("VARS + VMAP pack", PK, 1, 1), ("plain VARS pack", PP, 1, 1),
                            ("VMAP pack with variant 1's table beyond FMAP", vm_pack(v1=(FMAP_LEN + 4096, 2, 0)), 1, 0),
                            ("VMAP pack with variant 1 XTND 8", PKX, 1, 1)):
    sd = card(pk)
    for who, want, ver in (("P1", l0, "V1.000"), ("P2", l1, "V1.001")):
        v, t = tp_list(who, sd)
        want_p = [(TP_ADJ, who.lower() + ".lang")] if want else []
        check(v == 0 and t["id"] == PROD and t["ver"] == ver and t["packs"] == want_p,
              "%s listed for %s: id %s %s, packs %s (wanted %s)" % (pk_name, who, t["id"], t["ver"], t["packs"], want_p))
    for who in ("P3", "P4", "P5"):
        v, t = tp_list(who, sd)
        check(v == 0 and t["packs"] == [], "%s: not listed for %s (%s)" % (pk_name, who, t["packs"]))
v, t = tp_list("P2", card(PK))
check(loaded_n() == 0 and blob() == bytes(64), "listing loads nothing and copies no BLOB")
# a listing of the variant-1 image does not leak its variant into the next load, on the same power-on
ss(MC_HELLO)
ok, vm_ = ss(MC_MOUNT, t["names"].index("P1"))
ss(MC_PACK)
run_for(50)
check(loaded_n() == 1 and blob() == exp_blob(5, 0), "after listing P2, P1 loads as variant 0 (variant word %s)" % blob()[VW:VW + 4].hex())

# -- 8. h (packs without VARS) --------------------------------------------------------------------------------
print("8. a pack without VARS")
PN = plain_pack(vars_on=False)
accepted("v2 plain FMAP, no VARS: P1", "P1", PN, None, R_C, vwrite=False, runs=(1, 2))
refused("v2 plain FMAP, no VARS: P2 (not the pack's MTCH)", "P2", PN)
refused("v2 plain FMAP, no VARS: P3 (another IP CRC)", "P3", PN)
v = go("P1", file_pack())
ok, why = whole_disc(A, {200: REPL[:2048]})
check(v & MOUNT_PACK and loaded_n() == 1 and blob() == pattern(64, 9) and ok, "v1 FILE pack: P1 loads, the sector replaced, BLOB exact %s" % why)
accepted("no VARS, XTND 8 and a run in the appended sectors: P1", "P1",
         plain_pack(vars_on=False, xtnd_sec=8, runs=[(STORE_END, 2, 0, zcrc(2), zlib.crc32(REPL[:4096]))]), None,
         rep(STORE_END, REPL[:4096]), extra=8, vwrite=False)
check(toc_fads(toc) == (TOC0[0], TOC0[1] + 8, TOC0[2] + 8), "TOC shifted by 8 (%s)" % (toc_fads(toc),))


# -- 9. MC_PACK_DISC after the change --------------------------------------------------------------------------
print("9. physical disc: a VARS record whose ENTR fails is skipped; VMAP on a disc")
DIDP = b"T-88888   V1.000"
PDISC = "SAROO/TRANS/T-88888.lang"
CRC_A, CRC_B = 0xaaaa0001, 0xbbbb0002
MSG_OFF = 0xa0000


def dm(did, crc, fad=1000):
    return {"mtch": did + struct.pack("<IIII", crc, 0x22222222, fad, 4096),
            "entr": struct.pack("<IHHI", fad, 100, 0, 0x06004000) + bytes(range(1, 13))}


def dbad(did, crc, fad=1000):
    d = dm(did, crc, fad)
    d["entr"] = struct.pack("<IHHI", fad, 100, 0, 0x06004001) + bytes(range(1, 13))   # odd entry address
    return d


def dpack(own, recs, extra=(), seed=3, word=0xffffffff, vword=VW, fmap=None):
    secs = [(b"MTCH", own["mtch"]), (b"ENTR", own["entr"]), (b"BLOB", blobsec(seed)), (b"DISC", struct.pack("<I", word)),
            (b"VARS", vars_sec(recs, vword))]
    return container(secs + list(extra))


def pcall(pack, did=DIDP, crc=CRC_A, arg=1):
    power_on(card(None, {PDISC: pack} if pack else None))
    ss(MC_HELLO)
    m.uc.mem_write(0x610a0000, did + struct.pack("<I", crc))
    ok, v = ss(MC_PACK_DISC, arg)
    run_for(50)
    return v if ok else None


def pmsg():
    return bytes(m.uc.mem_read(0x610a0000, 56))


OWN = dm(b"T-88888   V0.999", CRC_A)
GOOD1 = dm(DIDP, CRC_A, 2000)
v = pcall(dpack(OWN, [dbad(DIDP, CRC_A, 1000), GOOD1]))
check(v == 1 and pmsg() == GOOD1["mtch"] + GOOD1["entr"] and blob()[VW:VW + 4] == b"\0\0\0\1",
      "arg 1: record 0 matches the 20 bytes but its ENTR fails (odd address): skipped, record 1 used as variant 1 (%s)" % v)
v = pcall(dpack(OWN, [dbad(DIDP, CRC_A, 1000), GOOD1]), arg=0)
check(v == 1 and pmsg() == GOOD1["mtch"] + GOOD1["entr"] and blob()[VW:VW + 4] == b"\0\0\0\1", "arg 0: the same (%s)" % v)
v = pcall(dpack(OWN, [dbad(DIDP, CRC_A, 1000), dbad(DIDP, CRC_A, 2000)]))
check(v == 0 and not loaded_n() and blob() == bytes(64), "every matching record's ENTR fails: refused (%s)" % v)
OWNBAD = dbad(DIDP, CRC_A, 1000)
v = pcall(dpack(OWNBAD, [GOOD1]))
check(v == 1 and pmsg() == GOOD1["mtch"] + GOOD1["entr"] and blob()[VW:VW + 4] == b"\0\0\0\0",
      "the pack's own MTCH matches but its ENTR fails: falls to VARS record 0 (variant word 0) (%s, %s)" % (v, blob()[VW:VW + 4].hex()))
v = pcall(dpack(dm(DIDP, CRC_A, 1000), [dm(DIDP, CRC_B, 2000)]), crc=CRC_B)
check(v == 1 and blob()[VW:VW + 4] == b"\0\0\0\0", "(control) own MTCH matches nothing in the disc's CRC: VARS record 0 is variant 0 even for the second CRC")
DA, DB = dm(DIDP, CRC_A, 1000), dm(DIDP, CRC_B, 2000)
tabs = [[(3000, 1, 0, 0x1234, zlib.crc32(REPL[:2048]))], [(3002, 1, 0, 0x5678, zlib.crc32(REPL[:2048])), (3004, 1, 2048, 0x5678, zlib.crc32(REPL[2048:4096]))]]
fm, tabo = fmap_vmap(tabs)


def dvm(tab_edit=None, xts=(0, 0), seed=3):
    vm = b"".join(struct.pack("<III", tabo[i], len(tabs[i]), xts[i]) for i in range(2))
    if tab_edit:
        vm = tab_edit(vm)
    return dpack(DA, [DA, DB], extra=[(b"FMAP", fm), (b"VMAP", vm)], seed=seed)


v = pcall(dvm(), crc=CRC_B)
check(v == 1 and pmsg() == DB["mtch"] + DB["entr"] and blob()[VW:VW + 4] == b"\0\0\0\1", "VARS + FMAP + VMAP pack on a disc: variant 1 selected, the run tables are not checked against a disc (%s)" % v)
v = pcall(dvm(), crc=CRC_A)
check(v == 1 and pmsg() == DA["mtch"] + DA["entr"] and blob()[VW:VW + 4] == b"\0\0\0\0", "same, variant 0 (%s)" % v)
v = pcall(dvm(lambda x: x[:12] + struct.pack("<III", 0xfffffff0, 1, 0)), crc=CRC_B)
check(v == 0, "disc, variant 1 table offset out of FMAP: refused (%s)" % v)
v = pcall(dvm(lambda x: x[:12] + struct.pack("<III", tabo[1], 2, 8)), crc=CRC_B)
check(v == 0, "disc, variant 1 with an XTND count: refused as for any disc pack with XTND (%s)" % v)
v = pcall(dvm(lambda x: x[:12] + struct.pack("<III", tabo[1], 2, 8)), crc=CRC_A)
check(v == 1 and blob()[VW:VW + 4] == b"\0\0\0\0", "disc, variant 0 of that pack (no XTND count): loads (%s)" % v)


# -- 10. a pack made by roo.lang's merge_variants (optional: needs ROO_LANG=<roo.lang checkout>) ---------------
ROO = os.environ.get("ROO_LANG")
if ROO:
    print("10. roo.lang merge_variants output, loaded by the firmware")
    sys.path.insert(0, os.path.join(ROO, "tools"))
    import eng_fmap

    def single(d, runs, xtnd=None):
        bl = bytearray(blobsec(5))
        bl[8 + VW:12 + VW] = bytes(4)    # the builder leaves the variant word 0
        secs = [(b"MTCH", d["mtch"]), (b"ENTR", d["entr"]), (b"BLOB", bytes(bl)), (b"FMAP", fmap_plain(runs))]
        if xtnd:
            secs.append((b"XTND", struct.pack("<I", xtnd)))
        return container(secs)

    MG = eng_fmap.merge_variants([single(A, runs_v0()), single(B, runs_v1())], VW)
    _, mg = eng_fmap.parse_pack(MG)
    check(len(mg[b"FMAP"]) < 2 * 8192, "merged FMAP stores the 8192 shared bytes once (FMAP %d bytes)" % len(mg[b"FMAP"]))
    accepted("merged pack, P1", "P1", MG, 0, R_A, runs=(1, 4))
    accepted("merged pack, P2", "P2", MG, 1, R_B, runs=(2, 4))
    refused("merged pack, P3 (no record)", "P3", MG)
    MX = eng_fmap.merge_variants([single(A, runs_v0()), single(B, runs_v1(True), 8)], VW)
    accepted("merged pack with XTND on variant 1, P2", "P2", MX, 1, {**R_B, **APP1}, extra=8, runs=(3, 6))
    accepted("merged pack with XTND on variant 1, P1", "P1", MX, 0, R_A, runs=(1, 4))
    check(toc_fads(toc) == TOC0, "P1 TOC unchanged")
else:
    print("10. skipped: set ROO_LANG to a roo.lang checkout to load a merge_variants pack")

print("\n%d passed, %d failed" % (npass, len(fails)))
for w in fails:
    print("  FAILED:", w)
sys.exit(1 if fails else 0)
