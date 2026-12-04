#!/usr/bin/env python3
"""Drive the custom MCU firmware (../firmware/mcu) as the Saturn would.

Follows what the menu and then the stock BIOS do: list and mount an image,
hand over with MC_BOOT, then init, TOC, auth, IP read, the ISO9660 commands,
CDDA, seek, repeat, buffer-full and PUT. Prints timings and checks results.
Usage: fwtest.py MCUAPP.bin [fw.img]
"""
import os
import struct
import sys

from stm32h7 import Machine

CMOK, DRDY, CSCT, BFUL, PEND, DCHG, ESEL, EHST, ECPY, EFLS, SCDQ = (
    0x1, 0x2, 0x4, 0x8, 0x10, 0x20, 0x40, 0x80, 0x100, 0x200, 0x400)
STATUS = {0: "BUSY", 1: "PAUSE", 2: "STANDBY", 3: "PLAY", 4: "SEEK", 5: "SCAN",
          6: "OPEN", 7: "NODISC", 0xFF: "REJECT"}
MC_HELLO, MC_LIST, MC_MOUNT, MC_BOOT = 0x0102, 0x0103, 0x0104, 0x0105
MC_DIAG = 0x010B
MC_PACK = 0x010C
MOUNT_PACK = 0x0800
MOUNT_VERIFY = 0x0100               # with MOUNT_PACK: the pack has no verification record yet
TP_ADJ, TP_SD = 1, 3                # MC_TPICK_LIST kinds: the adjacent pack, a named one in the folder
MC_TPICK_LIST, MC_TPICK_SET = 0x010D, 0x010E
MC_FW_CHECK, MC_FW_UPDATE = 0x010F, 0x0111
MC_MANAGER = 0x0112
MC_UI_CONFIG, MC_GAME_SAVE, MC_UI_LASTTAB = 0x011A, 0x011B, 0x011C
MC_GAME_TRANS = 0x011D
MC_PACK_DISC = 0x0115
HELLO_AUTO, BOOT_CART_F, BOOT_AUTO = 0x0008, 0x0004, 0x0008
SD_IMAGE = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "fw.img")

HERE = os.path.dirname(os.path.abspath(__file__))
layout = dict(l.split() for l in open(os.path.join(HERE, "cards/fw/layout.txt")))
layout = {k: int(v) for k, v in layout.items()}

m = Machine(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else os.path.join(HERE, "fw.img"),
            trace=None, log=lambda *a: None)
f = m.fpga
fails = []


def check(cond, what):
    print("  %s: %s" % ("ok  " if cond else "FAIL", what))
    if not cond:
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


def cdc(name, cr, timeout=500, quiet=False):
    t0 = m.us()
    f.saturn_command(cr)
    ok = run_until(lambda: f.hirq & CMOK, timeout)
    r = f.saturn_read_resp()
    st = r[0] >> 8
    if not quiet:
        print("  %-20s %s -> %s %-6s hirq=%04x %.2f ms" % (
            name, " ".join("%04x" % c for c in cr), " ".join("%04x" % x for x in r),
            STATUS.get(st if st == 0xFF else st & 0x0F, "%02x" % st), f.hirq, (m.us() - t0) / 1000))
    if not ok:
        check(False, name + " got CMOK")
    return r


def status():
    r = cdc("get_status", [0, 0, 0, 0], quiet=True)
    return (r[0] >> 8) & 0x0F, ((r[2] & 0xFF) << 16) | r[3], r[0] & 0x0F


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


def sdram(off, n):
    return bytes(m.uc.mem_read(0x61000000 + off, n))


def play_fad(start, count, mode=0):
    s, e = 0x800000 | start, 0x800000 | count
    return [0x1000 | (s >> 16), s & 0xFFFF, (mode << 8) | (e >> 16), e & 0xFFFF]


def pattern(n, seed):
    return bytes((seed + i * 7) & 0xFF for i in range(n))


# -- boot and menu ----------------------------------------------------------
print("boot")
check(run_until(lambda: b"fw: ready" in m.console, 3000), "firmware ready (%.0f ms)" % ms())
check(sdram(0, 16) == b"SEGA SEGASATURN ", "ssfirm.bin loaded at CS0")
f.r[0x14] = 0x8000 | 0x3000                # the menu sets SAROO_EN + 4 MB cart

print("menu")
ok, v = ss(MC_HELLO)
check(ok and v == 0x101, "first hello -> %#x (cold boot)" % v)
ok, v = ss(MC_HELLO)
check(ok and v == 0x100, "second hello -> %#x (not cold)" % v)
ok, n = ss(MC_LIST)
names = [sdram(0x80010 + i * 128, 128).split(b"\0")[0].decode() for i in range(max(n, 0))]
check(ok and names == ["Alpha", "Test Game", "Zeta"], "list sorted: %s" % names)
ok, v = ss(MC_MOUNT, 0)
check(ok and v == 0x2000, "Alpha mounts with cart=1m from saroocfg.txt, no MOUNT_PACK without a pack file (%#x)" % v)
ok, v = ss(MC_MOUNT, 1)
check(ok and v == 0x3000 | MOUNT_PACK | MOUNT_VERIFY,
      "Test Game mounts with the default 4 MB cart, MOUNT_PACK for its pack file and MOUNT_VERIFY (not verified yet) (%#x)" % v)
check(f.hirq & DCHG, "disc change raised")


def pack_checks():
    run_for(50)                            # let the console drain
    return m.console.count(b"menu: pack check")


n0 = pack_checks()
ok, v = ss(MC_PACK)
check(ok and v == 0 and pack_checks() == n0 + 1, "MC_PACK runs the pack check once (%d)" % (pack_checks() - n0))
ok, v = ss(MC_BOOT, 0)
check(ok and v == 0, "boot handover")
check(pack_checks() == n0 + 1, "MC_BOOT after MC_PACK does not load the pack again (%d)" % (pack_checks() - n0))
check(sdram(0, 16) == bytes(16), "cartridge header hidden for the BIOS")
check(f.resp == [ord('C'), 0x4442, 0x4c4f, 0x434b], "power-on CDBLOCK signature")
f.saturn_clear_hirq(0xFFFF)

# -- what the BIOS does -----------------------------------------------------
print("BIOS boot sequence")
t0 = ms()
while status()[0] == 0 and ms() - t0 < 1000:
    run_for(10)
st, fad, _ = status()
check(st == 1 and fad == 150, "spin-up -> PAUSE at 150 after %.0f ms" % (ms() - t0))
cdc("init", [0x0401, 0, 0, 0x040F])
r = cdc("get_toc", [0x0200, 0, 0, 0])
toc = wbytes(read_fifo(204))
cdc("end_trans", [0x0600, 0, 0, 0])
check(be32(toc, 0) == 0x41000096, "TOC track 1 data at 150")
check(be32(toc, 4) == 0x01000000 | layout["audio_index1"], "TOC track 2 audio at %d" % layout["audio_index1"])
check(be32(toc, 101 * 4) & 0xFFFFFF == layout["audio_end"], "TOC leadout %d" % layout["audio_end"])
f.saturn_clear_hirq(EFLS | CSCT)
r = cdc("auth_device", [0xE000, 0, 0, 0])
check(r[0] >> 8 == 1 and r[3] == 150, "auth answers with the current status (PAUSE at 150)")
t0 = ms()
check(wait_hirq(CSCT, 300), "auth: CSCT after %.0f ms (real drive 127)" % (ms() - t0))
check(status()[0] == 0, "auth: status BUSY while authenticating")
check(wait_hirq(EFLS, 6000), "auth finished after %.0f ms (real drive 4448)" % (ms() - t0))
r = cdc("get_auth_status", [0xE100, 0, 0, 0])
check(r[1] == 4, "auth status 4 (Saturn disc)")
nlog = struct.unpack_from("<I", sdram(0xB0000, 4))[0]
logged = [struct.unpack_from("<14H", sdram(0xB0010 + i * 28, 28)) for i in range(nlog)]
cmds = [e for e in logged if e[0] >> 8 != 0xFF]    # MCU events (ffxx) aside
check(any(e[0] == 0xE000 for e in cmds) and cmds[0][0] >> 8 == 0x00 and cmds[0][9] > 1,
      "boot log: %d entries, status polls folded (%d), auth logged" % (nlog, cmds[0][9] if cmds else 0))

cdc("reset_selector", [0x48FC, 0, 0, 0])
cdc("set_cdev", [0x3000, 0, 0, 0])
f.saturn_clear_hirq(PEND | CSCT)
t0 = ms()
cdc("play IP", play_fad(150, 16))
check(wait_hirq(PEND, 1000), "PEND after 16 sectors")
dt = ms() - t0
check(90 < dt < 160, "16 sectors at 2x took %.0f ms (a real drive: ~112)" % dt)
r = cdc("get_sector_num", [0x5100, 0, 0, 0])
check(r[3] == 16, "16 sectors buffered")
check(sdram(0, 16) == bytes(16), "header still hidden while the IP is read")
cdc("get_del_data", [0x6300, 0, 0, 16])
data = wbytes(read_fifo(16 * 1024))
r = cdc("end_trans", [0x0600, 0, 0, 0])
check(data[:16] == b"SEGA SEGASATURN ", "IP.BIN arrives in order")
check(((r[0] & 0xFF) << 16 | r[1]) == 16 * 1024, "end_trans counts 16384 words")
r = cdc("get_sector_num", [0x5100, 0, 0, 0])
check(r[3] == 0, "get-then-delete emptied the partition")

# -- ISO9660 file commands ---------------------------------------------------
print("file system")
f.saturn_clear_hirq(EFLS)
t0 = ms()
cdc("change_dir root", [0x7000, 0, 0x00FF, 0xFFFF])
check(wait_hirq(EFLS, 1000), "root directory read in %.0f ms" % (ms() - t0))
check(sdram(0, 16) == b"SEGA SEGASATURN ", "header restored once the BIOS read past the IP")
r = cdc("get_file_scope", [0x7200, 0, 0, 0])
nfiles, drend, first = r[1], r[2] >> 8, r[3]
check(first == 2 and drend == 1, "scope: %d entries from fid %d, end of dir" % (nfiles, first))


def file_table(n):
    cdc("get_file_info all", [0x7300, 0, 0x00FF, 0xFFFF], quiet=True)
    raw = wbytes(read_fifo(n * 6))
    cdc("end_trans", [0x0600, 0, 0, 0], quiet=True)
    return [struct.unpack_from(">II4B", raw, i * 12) for i in range(n)]


def read_file(fid, size):
    f.saturn_clear_hirq(EFLS | PEND)
    cdc("read_file fid %d" % fid, [0x7400, 0, 0x0000 | (fid >> 16), fid & 0xFFFF])
    check(wait_hirq(EFLS, 2000), "file read finished")
    nsec = cdc("get_sector_num", [0x5100, 0, 0, 0], quiet=True)[3]
    cdc("get_del_data", [0x6300, 0, 0, nsec], quiet=True)
    got = wbytes(read_fifo(nsec * 1024))
    cdc("end_trans", [0x0600, 0, 0, 0], quiet=True)
    return got[:size]


ft = file_table(nfiles)
for e in ft:
    print("    fad=%d size=%d attr=%02x" % (e[0], e[1], e[5]))
bin0 = [i for i, e in enumerate(ft) if e[1] == 5000]
dirs = [i for i, e in enumerate(ft) if e[5] & 0x02]
check(len(bin0) == 1 and len(dirs) == 1, "root has 0.BIN and DATA/")
if bin0:
    check(read_file(2 + bin0[0], 5000) == pattern(5000, 1), "0.BIN contents")
if dirs:
    f.saturn_clear_hirq(EFLS)
    d = 2 + dirs[0]
    cdc("change_dir DATA", [0x7000, 0, d >> 16, d & 0xFFFF])
    check(wait_hirq(EFLS, 1000), "DATA directory read")
    r = cdc("get_file_scope", [0x7200, 0, 0, 0])
    ft = file_table(r[1])
    f1 = [i for i, e in enumerate(ft) if e[1] == 9000]
    check(len(f1) == 1, "DATA/FILE1.DAT listed")
    if f1:
        check(read_file(2 + f1[0], 9000) == pattern(9000, 2), "FILE1.DAT contents")

# -- CDDA ----------------------------------------------------------------------
print("CDDA")
f.saturn_clear_hirq(PEND)
t_cmd = ms()
cdc("play track 2", [0x1000, 0x0201, 0x0000, 0x0201])
trace = []
while not (f.hirq & PEND) and ms() - t_cmd < 6000:
    st, fad, _ = status()
    trace.append((ms(), st, fad))
    run_for(20)
t_pend = ms()
st, fad, _ = status()
plays = [t for t in trace if t[1] == 3]
seeks = [t for t in trace if t[1] == 4]
first_play = plays[0][0] if plays else t_cmd
check(len(seeks) > 0, "SEEK for %.0f ms before PLAY" % (first_play - t_cmd))
na = layout["audio_end"] - layout["audio_index1"]
check(abs((t_pend - first_play) - na / 75 * 1000) < 120,
      "PEND %.0f ms after PLAY began (track is %.0f ms)" % (t_pend - first_play, na / 75 * 1000))
# The reported FAD should advance at 75 sectors/s.
mid = [t for t in plays if t[0] - first_play > 500]
if len(mid) > 10:
    (ta, _, fa), (tb, _, fb) = mid[0], mid[-1]
    rate = (fb - fa) / (tb - ta) * 1000
    check(70 < rate < 80, "reported FAD advances at %.1f sectors/s" % rate)
    lag = (mid[0][0] - first_play) / 1000 * 75 - (fa - layout["audio_index1"])
    check(abs(lag) < 6, "reported FAD is the playing sector (%.1f sectors off)" % lag)
check(st == 1 and fad == layout["audio_end"] - 1, "PAUSE at the last sector (%d)" % fad)

# -- seek -----------------------------------------------------------------------
print("seek")
t0 = ms()
cdc("seek 160", [0x1180, 160, 0, 0])
while status()[0] in (0, 4) and ms() - t0 < 3000:
    run_for(2)
dt = ms() - t0
st, fad, _ = status()
check(st == 1 and fad == 160, "seek %d sectors took %.0f ms, PAUSE at 160" % (layout["audio_end"] - 160, dt))
cdc("pause", [0x11FF, 0xFFFF, 0, 0], quiet=True)
run_for(1)
st1 = status()[0]
run_for(30)
st2 = status()[0]
check(st1 == 0 and st2 == 1, "pause: BUSY 1 ms later (%s), PAUSE after 30 ms (%s)" % (STATUS.get(st1), STATUS.get(st2)))
# Seek to 0 stops the disc (Mednafen): BUSY with every position field ff,
# STANDBY about 34 ms later; a pause from there seeks back to FAD 150.
cdc("stop", [0x1100, 0, 0, 0], quiet=True)
run_for(5)
r1 = cdc("get_status", [0, 0, 0, 0], quiet=True)
run_for(40)
r2 = cdc("get_status", [0, 0, 0, 0], quiet=True)
check(r1[0] == 0x00FF and r1[1:] == [0xFFFF] * 3 and r2[0] == 0x02FF,
      "stop: %s, then %s (BUSY, then STANDBY, position ff)" % (
          " ".join("%04x" % x for x in r1), " ".join("%04x" % x for x in r2)))
cdc("pause", [0x11FF, 0xFFFF, 0, 0], quiet=True)
t0 = ms()
while status()[0] != 1 and ms() - t0 < 2000:
    run_for(2)
st, fad, _ = status()
check(st == 1 and fad == 150, "pause after stop seeks to 150 (%s at %d)" % (STATUS.get(st), fad))

# -- repeat ---------------------------------------------------------------------
print("repeat")
# The file reads left selector 0 filtering on FILE1.DAT; reset everything.
cdc("reset_selector", [0x48FC, 0, 0, 0], quiet=True)
f.saturn_clear_hirq(PEND)
cdc("play 200 x3", play_fad(200, 10, mode=2))
check(wait_hirq(PEND, 2000), "PEND after the repeats")
st, fad, rep = status()
n = cdc("get_sector_num", [0x5100, 0, 0, 0], quiet=True)[3]
check(rep == 2 and n == 30, "repeat count %d, %d sectors" % (rep, n))

# -- buffer full ----------------------------------------------------------------
print("buffer full")
cdc("reset_selector", [0x48FC, 0, 0, 0], quiet=True)
f.saturn_clear_hirq(PEND | BFUL)
cdc("play 250", play_fad(150, 250))
check(wait_hirq(BFUL, 3000), "BFUL")
run_for(50)
st, fad, _ = status()
n = cdc("get_sector_num", [0x5100, 0, 0, 0], quiet=True)[3]
check(st == 1 and n == 200, "drive paused with %d sectors buffered" % n)
cdc("delete 100", [0x6200, 0, 0, 100], quiet=True)
check(wait_hirq(PEND, 3000), "drive resumed and finished")
n = cdc("get_sector_num", [0x5100, 0, 0, 0], quiet=True)[3]
check(n == 150, "remaining 50 sectors arrived (%d buffered)" % n)
cdc("get_data first", [0x6100, 0, 0, 1], quiet=True)
first = wbytes(read_fifo(1024))
cdc("end_trans", [0x0600, 0, 0, 0], quiet=True)
cdc("sector info", [0x5400, 0, 0, 0])
n0 = cdc("get_sector_num", [0x5100, 0, 0, 0], quiet=True)[3]
f.saturn_clear_hirq(EHST)
cdc("get_del 2", [0x6300, 0, 0, 2], quiet=True)
check(not f.hirq & EHST, "get data raises DRDY but not EHST")
nmid = cdc("get_sector_num", [0x5100, 0, 0, 0], quiet=True)[3]
check(nmid == n0 - 2, "get-then-delete takes the sectors out at once (%d -> %d)" % (n0, nmid))
read_fifo(300)
cdc("end_trans", [0x0600, 0, 0, 0], quiet=True)
check(f.hirq & EHST, "end-transfer raises EHST")
f.saturn_clear_hirq(EHST)
r = cdc("end_trans again", [0x0600, 0, 0, 0], quiet=True)
check(not f.hirq & EHST and r[1] == 0xFFFF, "end-transfer with no transfer: ffff, no EHST")
n1 = cdc("get_sector_num", [0x5100, 0, 0, 0], quiet=True)[3]
check(n1 == n0 - 2, "get-then-delete read in part removes both sectors (%d -> %d)" % (n0, n1))

# -- PUT ------------------------------------------------------------------------
print("put")
cdc("reset_selector", [0x4804, 0, 0, 0], quiet=True)
words = [(i * 3) & 0xFFFF for i in range(1024)]
cdc("put 1 sector", [0x6400, 0, 0x0100, 1])
f.saturn_write_fifo(words)
run_for(5)
r = cdc("end_trans", [0x0600, 0, 0, 0])
check(((r[0] & 0xFF) << 16 | r[1]) == 1024, "put counted 1024 words")
r = cdc("get_sector_num", [0x5100, 0, 0x0100, 0])
check(r[3] == 1, "put sector stored in partition 1")
cdc("get_data", [0x6100, 0, 0x0100, 1], quiet=True)
back = read_fifo(1024)
cdc("end_trans", [0x0600, 0, 0, 0], quiet=True)
check(back == words, "put data reads back")
check(f.overflow == 0, "FIFO never overflowed")

# -- OutRun: puts into partitions 3-8 while the drive streams into 0 ----------
print("put while streaming (OutRun pattern)")
cdc("reset_selector", [0x48FC, 0, 0, 0], quiet=True)
cdc("set_cddev 0", [0x3000, 0, 0x0000, 0], quiet=True)
f.saturn_clear_hirq(PEND | BFUL)
cdc("play 60", play_fad(200, 60), quiet=True)
sizes = [(3, 20), (4, 20), (5, 20), (6, 10), (7, 64), (8, 29)]
sent = {}
for pt, n in sizes:
    cdc("set_sector_length", [0x60FF, 0, 0, 0], quiet=True)
    r = cdc("put %d to %d" % (n, pt), [0x6400, 0, pt << 8, n], quiet=True)
    data = []
    for s_ in range(n):
        data += [(pt * 0x1111 + s_ * 31 + i) & 0xFFFF for i in range(1024)]
    for i in range(0, len(data), 512):
        f.saturn_write_fifo(data[i:i + 512])
        run_for(0.2)
    run_for(1)
    r = cdc("end_trans", [0x0600, 0, 0, 0], quiet=True)
    got = (r[0] & 0xFF) << 16 | r[1]
    check(got == n * 1024, "put %d sectors to partition %d: %d words" % (n, pt, got))
    sent[pt] = data
    # drain the stream the way the game does
    while True:
        k = cdc("get_sector_num", [0x5100, 0, 0, 0], quiet=True)[3]
        if k == 0:
            break
        cdc("get_del", [0x6300, 0, 0, k], quiet=True)
        read_fifo(1024 * k)
        cdc("end_trans", [0x0600, 0, 0, 0], quiet=True)
for pt, n in sizes:
    r = cdc("get_sector_num", [0x5100, 0, pt << 8, 0], quiet=True)
    check(r[3] == n, "partition %d holds %d sectors (%d)" % (pt, n, r[3]))
cdc("get partition 8", [0x6100, 0, 0x0800, 29], quiet=True)
back = read_fifo(29 * 1024)
cdc("end_trans", [0x0600, 0, 0, 0], quiet=True)
check(back == sent[8], "partition 8 reads back what was put")
check(f.overflow == 0, "FIFO never overflowed")

print("command log")
total = struct.unpack_from("<I", sdram(0x0B0000, 4))[0]
keep, cmax = struct.unpack_from("<HH", sdram(0x0B0000, 8), 4)
check(total > 0 and keep == 500 and cmax == 2300, "log head: %d entries" % total)
found = False
seqs = range(total) if total <= cmax else list(range(keep)) + list(range(total - (cmax - keep), total))
for seq in seqs:
    slot = seq if seq < keep else keep + (seq - keep) % (cmax - keep)
    e = struct.unpack("<14H", sdram(0x0B0010 + slot * 28, 28))
    if e[0] == 0x5100 and e[2] == 0x0800 and e[13] == 1:
        found = e[7] == 29
check(found, "logged get_sector_num shows the real response (29 sectors)")

print("log file")
ok, v = ss(MC_HELLO)
check(b"log: saved" in m.console, "previous boot's log written to the card")

print("drive diagnostics")
text = (b"\r\n# drive diagnostics (menu, test)\r\nmailbox: 1000 x ss_call(MC_AREA) took 41000 ticks\r\n"
        b"track  1: ctl/adr 41 (data) FAD 150\r\n\0")
m.uc.mem_write(0x61000000 + 0x0A0000, text)
ok, v = ss(MC_DIAG)
check(ok and v == len(text) - 1, "MC_DIAG appended %d bytes (%d)" % (len(text) - 1, v))
check(b"diag: appended" in m.console, "append logged on the console")
img = bytes(m.sd)
head = img.find(b"entries. n  time_s")
at = img.find(b"# drive diagnostics (menu, test)")
check(head >= 0 and at > head and b"track  1: ctl/adr 41 (data) FAD 150" in img[at:at + 400],
      "boot log keeps its entries and the diagnostics follow them on the card")
print("pack check fallback")
ok, v = ss(MC_MOUNT, 1)
n0 = pack_checks()
ok, v = ss(MC_BOOT, 0)
check(ok and v == 0 and pack_checks() == n0 + 1, "MC_BOOT without MC_PACK (old menu) loads the pack itself, once (%d)" % (pack_checks() - n0))
ok, v = ss(MC_MOUNT, 1)
n0 = pack_checks()
ok, v = ss(MC_PACK)
ok2, v2 = ss(MC_BOOT, BOOT_CART := 4)
check(ok and ok2 and pack_checks() == n0 + 1, "MC_PACK then MC_BOOT(BOOT_CART) loads once (%d)" % (pack_checks() - n0))
ok, v = ss(MC_HELLO)
check(ok and v == (0x0100 | 2 | 0x3000), "MC_HELLO after the cart boot reports the game pending (%#x)" % v)
n0 = pack_checks()
ok, v = ss(MC_MOUNT, 1)
ok, v = ss(MC_BOOT, 0)
check(pack_checks() == n0 + 1, "a new mount clears the MC_PACK flag: the next boot without MC_PACK loads again (%d)" % (pack_checks() - n0))

ok, v = ss(0x01FF)
check(ok and v == -1, "an unknown command still answers -1 (what an old MCU does for MC_DIAG)")


# -- translation pack picker (Z in the menu): MC_TPICK_LIST / MC_TPICK_SET, /SAROO/trans.txt --
print("translation pack picker")


def sd_file(path):
    """A file of the card's FAT32 volume as the MCU left it, or None."""
    img = bytes(m.sd)
    p0 = struct.unpack_from("<I", img, 446 + 8)[0] * 512
    bps, spc, rsv, nfats = struct.unpack_from("<HBHB", img, p0 + 11)
    fatsz = struct.unpack_from("<I", img, p0 + 36)[0]
    cur = struct.unpack_from("<I", img, p0 + 44)[0]
    fat0 = p0 + rsv * bps
    data0 = fat0 + nfats * fatsz * bps

    def chain(c):
        while 2 <= c < 0x0FFFFFF8:
            yield c
            c = struct.unpack_from("<I", img, fat0 + 4 * c)[0] & 0x0FFFFFFF

    def read(c):
        return b"".join(img[data0 + (x - 2) * spc * bps:][:spc * bps] for x in chain(c))

    size = 0
    for part in path.strip("/").split("/"):
        base, _, ext = part.upper().partition(".")
        want = (base.ljust(8) + ext.ljust(3)).encode()
        data, found = read(cur), None
        for off in range(0, len(data), 32):
            e = data[off:off + 32]
            if e[0] == 0:
                break
            if e[0] != 0xE5 and e[11] != 0x0F and e[:11] == want:
                found = e
                break
        if found is None:
            return None
        cur = (struct.unpack_from("<H", found, 20)[0] << 16) | struct.unpack_from("<H", found, 26)[0]
        size = struct.unpack_from("<I", found, 28)[0]
    return read(cur)[:size] if cur else b""


def tp_list(idx, menu=True):
    """The menu is up (MC_HELLO: nothing mounted) unless menu is False."""
    if menu:
        ss(MC_HELLO)
    ok, v = ss(MC_TPICK_LIST, idx)
    b = sdram(0xA2000, 0x140 + 16 * 64)
    z = lambda o, n: b[o:o + n].split(b"\0")[0].decode()
    packs = [(b[0x140 + i * 64], z(0x141 + i * 64, 63)) for i in range(b[0])]
    return v, dict(n=b[0], capped=b[1] & 1, cur=b[2], stale=b[3], id=z(0x10, 16), ver=z(0x20, 8),
                   path=z(0x40, 256), packs=packs)


def tp_set(idx, choice):
    return ss(MC_TPICK_SET, idx | choice << 9)[1]


def loaded():
    run_for(50)
    return m.console.count(b"trans: loaded")


def blob():
    return sdram(0x800000, 32)


def mount_pack(idx, with_pack_cmd=True):
    """MC_HELLO (the menu is up), MC_MOUNT, MC_PACK; the MOUNT_PACK bit."""
    ss(MC_HELLO)
    ok, v = ss(MC_MOUNT, idx)
    if with_pack_cmd:
        ss(MC_PACK)
    run_for(50)
    return bool(v & MOUNT_PACK)


init = [l + "\n" for l in open(os.path.join(HERE, "cards/fw/SAROO/trans.txt")).read().split("\n") if l]
check(sd_file("/SAROO/trans.txt") == "".join(init).encode() and len("".join(init)) == 8190,
      "the card reader sees trans.txt as written (8190 bytes, 2 under the bound)")
ss(MC_HELLO)
tp_blob0, n_loaded = blob(), loaded()

v, t = tp_list(1)
check(v == 0 and t["id"] == "T-99999" and t["ver"] == "V1.000" and t["path"] == "/SAROO/ISO/Test Game/test.cue",
      "listing an unmounted game reports its product ID, version and path: %s" % t)
check(sorted(t["packs"]) == [(TP_SD, "alt.lang"), (TP_SD, "alt2.lang")] and t["n"] == 2 and not t["capped"],
      "the packs in the game's folder that match the disc are listed: not test.lang (invalid), "
      "other.lang (Alpha's), junk.lang, badcrc.lang (first-read CRC), notes.txt, or /SAROO/TRANS (%s)" % t["packs"])
check(t["cur"] == 0 and t["stale"] == 2,
      "a malformed later line is ignored; the valid line names a pack that is not for this disc (cur %d, stale %d)" % (t["cur"], t["stale"]))
check(blob() == tp_blob0 and loaded() == n_loaded, "listing copies no pack and loads nothing")
ok, v = ss(MC_MOUNT, 1)
check(ok and v & ~MOUNT_VERIFY == 0x3000 | MOUNT_PACK, "a normal mount follows a listing (%#x)" % v)
v0, t0 = tp_list(0, False)
check(v0 == -2, "with another game mounted, listing is refused (%d)" % v0)
v1, t1 = tp_list(1, False)
check(v1 == 0 and t1["n"] == 2, "the mounted game itself lists in place")
n0 = m.console.count(b"menu: pack check")
ok, v = ss(MC_PACK)
run_for(50)
check(ok and v == 0 and m.console.count(b"menu: pack check") == n0 + 1 and b"trans: ignored /SAROO/TRANS/other.lang" in m.console,
      "MC_PACK after the listings still runs its check: the saved pack is attempted and rejected, no fallback")
v, t = tp_list(0)
check(v == 0 and t["cur"] == 1 and t["packs"] == [(TP_SD, "alpha2.lang")],
      "Alpha: None saved; of the packs in /SAROO/ISO only its own is listed (%s)" % t["packs"])
v, t = tp_list(2)
check(v == 0 and t["packs"] == [(TP_ADJ, "Zeta.lang")] and not t["capped"] and t["stale"] == 1 and t["cur"] == 0,
      "Zeta: its adjacent pack is listed as that; the saved pack is gone: stale 1 (%s)" % t["packs"])
check(tp_list(99)[0] == -4, "a bad index answers -4")

# Overflow: Alpha's line would grow by 11 bytes, past 8192; the file stays as it was.
v, t = tp_list(0)
r = tp_set(0, 2)
check(r == -3 and sd_file("/SAROO/trans.txt") == "".join(init).encode() and sd_file("/SAROO/trans.tmp") is None,
      "a save past the size bound fails (%d) and leaves trans.txt as it was" % r)
v, t = tp_list(1)
check(tp_set(2, 0) == -2, "a save for a game other than the last listed one is refused")
check(tp_set(1, 2 + t["n"]) == -3, "a choice past the list is refused")

# Saving a named pack: the game's line is replaced, other lines stay, no temp file is left.
v, t = tp_list(1)
names = [n for _, n in t["packs"]]
r = tp_set(1, 2 + names.index("alt.lang"))
want = [l for l in init if not l.startswith("Test Game/")] + ["Test Game/test.cue = sd:alt.lang\n"]
check(r == 0 and sd_file("/SAROO/trans.txt") == "".join(want).encode() and sd_file("/SAROO/trans.tmp") is None,
      "saving a pack replaces the game's lines (malformed one too), keeps the rest in order, leaves no trans.tmp")
v, t = tp_list(1)
check(t["cur"] == 2 + names.index("alt.lang") and t["stale"] == 0, "the list reports the saved choice")
n0 = loaded()
check(mount_pack(1) and loaded() == n0 + 1 and blob() == pattern(32, 22), "MC_PACK loads the chosen pack, and its BLOB is in cart SDRAM")
ss(MC_HELLO)
ok, v = ss(MC_MOUNT, 1)
check(ok and v == 0x3000 | MOUNT_PACK, "once a pack has loaded, its next mount has no MOUNT_VERIFY (%#x)" % v)

# Replace it with another: still one line.
v, t = tp_list(1)
names = [n for _, n in t["packs"]]
r = tp_set(1, 2 + names.index("alt2.lang"))
txt = sd_file("/SAROO/trans.txt")
check(r == 0 and txt.count(b"Test Game/test.cue") == 1 and txt.endswith(b"Test Game/test.cue = sd:alt2.lang\n"), "a second save replaces, not appends")
n0 = loaded()
check(mount_pack(1) and loaded() == n0 + 1 and blob() == pattern(32, 23), "the replaced choice loads alt2.lang")
ss(MC_HELLO)
ss(MC_MOUNT, 1)
n0 = loaded()
ok, v = ss(MC_BOOT, 0)
check(ok and loaded() == n0 + 1 and blob() == pattern(32, 23), "MC_BOOT without MC_PACK (old menu) honours the choice too")

# The translation switch is independent of the selected pack.
ss(MC_HELLO)
saved_choice = sd_file("/SAROO/trans.txt")
ok, v = ss(MC_GAME_TRANS, 1 | (2 << 9))
n0 = loaded()
check(ok and v == 0 and not mount_pack(1) and loaded() == n0,
      "disabled translation suppresses mount flag and explicit pack load")
check(sd_file("/SAROO/trans.txt") == saved_choice, "disabling translation retains the selected pack")
ss(MC_HELLO)
ok, v = ss(MC_GAME_TRANS, 1 | (3 << 9))
check(ok and v == 2, "translation override query reports disabled")
ss(MC_MOUNT, 1)
ss(MC_BOOT, 0)
check(loaded() == n0, "disabled translation also suppresses old-menu boot fallback")
ss(MC_HELLO)
ss(MC_GAME_TRANS, 1)
check(mount_pack(1), "inherit restores the existing selected pack")

# None: nothing is attempted, so no MOUNT_PACK and no check message.
v, t = tp_list(1)
check(tp_set(1, 1) == 0 and sd_file("/SAROO/trans.txt").endswith(b"Test Game/test.cue = none\n"), "None saves 'none'")
n0, c0 = loaded(), m.console.count(b"menu: pack check")
check(not mount_pack(1) and loaded() == n0, "None: MOUNT_PACK is not set and no pack loads")
check(b"trans: translation off for /SAROO/ISO/Test Game/test.cue" in m.console, "None is logged")
ss(MC_HELLO)
ss(MC_MOUNT, 1)
ss(MC_BOOT, 0)
check(loaded() == n0, "None: MC_BOOT without MC_PACK loads nothing")
v, t = tp_list(1)
check(t["cur"] == 1, "the list reports None")

# Automatic: the line is removed and today's search applies (adjacent test.lang is invalid, so TRANS).
check(tp_set(1, 0) == 0 and sd_file("/SAROO/trans.txt") == "".join(want[:-1]).encode(), "Automatic removes the game's line")
v, t = tp_list(1)
check(t["cur"] == 0 and t["stale"] == 0, "the list reports Automatic")
n0 = loaded()
check(mount_pack(1) and loaded() == n0 + 1 and blob() == pattern(32, 11), "Automatic loads by the automatic search again")

# A saved pack that has since gone: Automatic, with a log line.
n0 = loaded()
check(mount_pack(2) and loaded() == n0 + 1 and blob() == pattern(32, 44), "Zeta: its saved pack is missing, so the adjacent Zeta.lang loads")
check(b"trans: chosen pack /SAROO/TRANS/missing.lang is gone, using automatic" in m.console, "the stale choice is logged")
v, t = tp_list(2)
check(tp_set(2, 2) == 0 and sd_file("/SAROO/trans.txt").endswith(b"Zeta.iso = adjacent\n"), "the adjacent pack is saved as 'adjacent'")
v, t = tp_list(2)
check(t["cur"] == 2 and t["stale"] == 0, "and read back")
ss(MC_HELLO)
check(sd_file("/SAROO/trans.tmp") is None, "no temp file at the end")

print("autostart off")
ok, v = ss(MC_MOUNT, 1)
ok, v = ss(MC_BOOT, BOOT_AUTO)
run_for(50)
check(ok and b"autostart:" not in m.console, "no autostart setting: BOOT_AUTO writes no marker and nothing is logged")

# -- autostart: each step is a new power-on (a new Machine) on the card the last one left --
print("autostart")


def power_on(sd):
    global m, f
    m = Machine(sys.argv[1], SD_IMAGE, trace=None, log=lambda *a: None)
    m.sd = bytearray(sd)
    f = m.fpga
    run_until(lambda: b"fw: ready" in m.console, 3000)
    f.r[0x14] = 0x8000 | 0x3000
    run_for(50)


def console_has(text):
    run_for(50)
    return text in m.console


base = open(SD_IMAGE, "rb").read()
on = base.replace(b";autostart = last", b" autostart = last", 1)
check(on != base, "the card's saroocfg.txt has the ;autostart = last line to switch on (rebuild fw.img with mkfwdisc.py)")

power_on(base)
ok, v = ss(MC_HELLO)
check(ok and v == 0x101, "setting absent: the cold hello has no HELLO_AUTO (%#x)" % v)

power_on(on)
ok, v = ss(MC_HELLO)
check(ok and v == 0x101 | HELLO_AUTO, "setting present: the cold hello has HELLO_AUTO (%#x)" % v)
ok, v = ss(MC_HELLO)
check(ok and v == 0x100, "the next hello (a Reset) has neither HELLO_COLD nor HELLO_AUTO (%#x)" % v)
ss(MC_LIST)
ss(MC_MOUNT, 1)
check(not console_has(b"autostart: marker"), "a mount alone writes no marker")
ok, v = ss(MC_BOOT, 0)
check(not console_has(b"autostart: marker"), "a boot without BOOT_AUTO writes no marker")

power_on(on)
ss(MC_HELLO)
ss(MC_LIST)
ss(MC_MOUNT, 1)
ok, v = ss(MC_BOOT, BOOT_AUTO)
check(ok and v == 0 and console_has(b"autostart: marker written"), "BOOT_AUTO after the bit writes the marker")
ok, v = ss(MC_HELLO)
check(ok and v == 0x100, "the game's Reset after an autostart boot is not cold, no HELLO_AUTO (%#x)" % v)
sd_marker = bytes(m.sd)

power_on(sd_marker)
ok, v = ss(MC_HELLO)
check(ok and v == 0x101, "marker present: the cold hello has no HELLO_AUTO (%#x)" % v)
check(console_has(b"autostart: skipped"), "the skip is logged on the console")
check(b"# autostart skipped" in bytes(m.sd), "the reason is in /SAROO/fw_bootlog.txt after its rewrite")
ok, v = ss(MC_HELLO)
check(ok and v == 0x100, "the hello after the skip is a plain one (%#x)" % v)
sd_skipped = bytes(m.sd)

power_on(sd_skipped)
ok, v = ss(MC_HELLO)
check(ok and v == 0x101 | HELLO_AUTO, "the skip removed the marker: the next cold hello autostarts again (%#x)" % v)

# The marker stays until the BIOS reads past the IP (FAD 166), then goes.
ss(MC_LIST)
ss(MC_MOUNT, 1)
ss(MC_BOOT, BOOT_AUTO)
check(console_has(b"autostart: marker written"), "marker written again")
t0 = ms()
while status()[0] == 0 and ms() - t0 < 1000:
    run_for(10)
cdc("init", [0x0401, 0, 0, 0x040F], quiet=True)
cdc("reset_selector", [0x48FC, 0, 0, 0], quiet=True)
cdc("set_cdev", [0x3000, 0, 0, 0], quiet=True)
f.saturn_clear_hirq(PEND | CSCT)
cdc("play IP", play_fad(150, 16), quiet=True)
check(wait_hirq(PEND, 1000), "the IP (FAD 150-165) was read")
check(not console_has(b"autostart: marker cleared"), "reading only the IP leaves the marker")
f.saturn_clear_hirq(PEND | CSCT)
cdc("play 166", play_fad(166, 10), quiet=True)
check(wait_hirq(PEND, 1000), "FAD 166 onward was read")
check(console_has(b"autostart: marker cleared"), "the first read past the IP removes the marker (from main_task)")
sd_started = bytes(m.sd)

power_on(sd_started)
ok, v = ss(MC_HELLO)
check(ok and v == 0x101 | HELLO_AUTO, "after the game started, the next cold hello autostarts (%#x)" % v)

# Through the cartridge: the pending-game hello never carries the bit.
ss(MC_LIST)
ss(MC_MOUNT, 1)
ss(MC_PACK)
ss(MC_BOOT, BOOT_CART_F | BOOT_AUTO)
check(console_has(b"autostart: marker written"), "BOOT_CART | BOOT_AUTO writes the marker")
ok, v = ss(MC_HELLO)
check(ok and v & 2 and not v & HELLO_AUTO and not v & 1, "the HELLO_GAME reply has no HELLO_AUTO or HELLO_COLD (%#x)" % v)
ok, v = ss(MC_HELLO)
check(ok and v == 0x100, "the menu's own hello after it is plain (%#x)" % v)

# -- MCU app and ssfirm updates from the menu (MC_FW_CHECK / MC_FW_UPDATE), firmware/FIRMWARE_UPDATE.md --
print("firmware update")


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


def fw_card(files, drop=()):
    """The base card plus files (path -> bytes), minus the paths in drop."""
    fat = Fat(bytearray(base))
    for p in drop:
        fat.delete(p)
    for p, d in files.items():
        fat.put(p, d)
    return fat.img


def fw_boot(files, drop=()):
    power_on(fw_card(files, drop))
    ss(MC_HELLO)


def fw_info():
    b = sdram(0xA1000, 0x30)
    u32 = lambda o: struct.unpack_from("<I", b, o)[0]
    u16 = lambda o: struct.unpack_from("<H", b, o)[0]
    return dict(app=u32(0x20), ss=u32(0x24), app_st=u16(0x28), ss_st=u16(0x2A))


def card_file(p):
    return Fat(bytearray(m.sd)).get(p)


def ls(path, img=None):
    """Name -> contents of the files of a folder of the card (short names), or None if it isn't there."""
    fat = Fat(bytearray(m.sd if img is None else img))
    c, n = fat.walk(path + "/x")
    if c is None:
        return None
    out = {}
    for cl in fat.chain(c):
        for o in range(0, fat.cs, 32):
            e = fat.off(cl) + o
            if fat.img[e] == 0:
                return out
            if fat.img[e] == 0xE5 or fat.img[e + 11] == 0x0F or fat.img[e + 11] & 0x18:
                continue
            nm = bytes(fat.img[e:e + 8]).decode().strip() + "." + bytes(fat.img[e + 8:e + 11]).decode().strip()
            first = (struct.unpack_from("<H", fat.img, e + 20)[0] << 16) | struct.unpack_from("<H", fat.img, e + 26)[0]
            size = struct.unpack_from("<I", fat.img, e + 28)[0]
            out[nm] = b"".join(bytes(fat.img[fat.off(x):fat.off(x) + fat.cs]) for x in fat.chain(first))[:size] if first else b""
    return out


APP, SSF = open(sys.argv[1], "rb").read(), Fat(bytearray(base)).get("SAROO/ssfirm.bin")
app_new = (APP + b"update 2".ljust(16, b"\0") if len(APP) + 16 <= 0x10000 else APP[:-8] + b"update 2")                        # a different image that is still valid
app_new2 = (APP + b"update 3".ljust(32, b"\0") if len(APP) + 32 <= 0x10000 else APP[:-8] + b"update 3")
ss_new = SSF[:-16] + b"update 2".ljust(16, b"\0")
ss_new2 = SSF[:-16] + b"update 3".ljust(16, b"\0")
SAROO_APP, SAROO_SS = b"SAROO's own mcuapp, kept by install.sh", b"SAROO's own ssfirm, kept by install.sh"
base_files = {"SAROO/mcuapp.bin": APP}


def vec(app, i, v):
    return app[:i * 4] + struct.pack("<I", v) + app[i * 4 + 4:]


ERR_NONE, ERR_SIZE, ERR_HEAD = 2, 3, 4

# Refused: the card must come out byte for byte as it went in.
bad = [
    ("too small", APP[:100], SSF[:0x3000], ERR_SIZE),
    ("too large", APP + bytes(65536 - len(APP) + 1), SSF + bytes(0x80000 - len(SSF) + 1), ERR_SIZE),
    ("bad SP / bad hardware ID", struct.pack("<I", 0x24000000) + APP[4:], b"SEGA SEGASATURX " + SSF[16:], ERR_HEAD),
    ("vector outside the image / IP size beyond the file", vec(APP, 5, 0x00020001),
     SSF[:0xE0] + struct.pack(">I", len(SSF) + 1) + SSF[0xE4:], ERR_HEAD),
    ("vector in ARM state", vec(APP, 7, 0x00001000), SSF[:0xE0] + struct.pack(">I", 0x80) + SSF[0xE4:], ERR_HEAD),
]
for what, a, s_, code in bad:
    fw_boot(dict(base_files, **{"SAROO/update/mcuapp.bin": a, "SAROO/update/ssfirm.bin": s_}))
    before = bytes(m.sd)
    ok, v = ss(MC_FW_CHECK)
    info = fw_info()
    check(ok and v == 0 and info["app"] == len(a) and info["ss"] == len(s_) and
          info["app_st"] == code and info["ss_st"] == code,
          "staged %s: MC_FW_CHECK reports sizes and reason %d (%s)" % (what, code, info))
    ok1, v1 = ss(MC_FW_UPDATE, 1)
    ok2, v2 = ss(MC_FW_UPDATE, 2)
    check(ok1 and ok2 and v1 == -code and v2 == -code, "staged %s: both updates refused with -%d (%d, %d)" % (what, code, v1, v2))
    check(bytes(m.sd) == before, "staged %s: the card is unchanged" % what)

fw_boot(base_files)
before = bytes(m.sd)
ok, v = ss(MC_FW_CHECK)
info = fw_info()
check(ok and v == 0 and info["app"] == 0xFFFFFFFF and info["ss"] == 0xFFFFFFFF and info["app_st"] == ERR_NONE and info["ss_st"] == ERR_NONE,
      "nothing staged: no sizes, reason 2 (%s)" % info)
ok, v = ss(MC_FW_UPDATE, 1)
ok2, v2 = ss(MC_FW_UPDATE, 2)
ok3, v3 = ss(MC_FW_UPDATE, 7)
check(v == -ERR_NONE and v2 == -ERR_NONE and v3 == -9 and bytes(m.sd) == before, "nothing staged, or a bad argument: refused, card unchanged (%d, %d, %d)" % (v, v2, v3))

# A good update. A leftover partial .new from an earlier cut must not matter.
fw_boot(dict(base_files, **{"SAROO/update/mcuapp.bin": app_new, "SAROO/update/ssfirm.bin": ss_new,
                            "SAROO/mcuapp.new": b"half a copy", "SAROO/ssfirm.new": b"half"}))
ok, v = ss(MC_FW_CHECK)
info = fw_info()
check(info["app"] == len(app_new) and info["ss"] == len(ss_new) and info["app_st"] == 0 and info["ss_st"] == 0,
      "good files staged: sizes and status OK (%s)" % info)
t0 = ms()
ok, v = ss(MC_FW_UPDATE, 1, 60000)
check(ok and v == 0, "mcuapp update answers 0 (%d), %.0f ms emulated" % (v, ms() - t0))
check(card_file("SAROO/mcuapp.bin") == app_new, "mcuapp.bin is the staged file")
check(card_file("SAROO/mcuapp.bak") == APP, "mcuapp.bak is the old file")
check(card_file("SAROO/mcuapp.new") is None, "mcuapp.new is gone")
check(card_file("SAROO/update/mcuapp.bin") is None, "the staged mcuapp.bin is removed")
check(card_file("SAROO/mcuapp_saroo.bin") == SAROO_APP, "mcuapp_saroo.bin is untouched")
check(card_file("SAROO/ssfirm.bin") == SSF and card_file("SAROO/update/ssfirm.bin") == ss_new, "ssfirm.bin and its staged file are not touched by the mcuapp update")
t0 = ms()
ok, v = ss(MC_FW_UPDATE, 2, 120000)
check(ok and v == 0, "ssfirm update answers 0 (%d), %.0f ms emulated" % (v, ms() - t0))
check(card_file("SAROO/ssfirm.bin") == ss_new and card_file("SAROO/ssfirm.bak") == SSF and
      card_file("SAROO/ssfirm.new") is None and card_file("SAROO/update/ssfirm.bin") is None,
      "ssfirm.bin is the staged file, ssfirm.bak the old one, no .new, staged file removed")
ok, v = ss(MC_FW_CHECK)
info = fw_info()
check(info["app"] == 0xFFFFFFFF and info["ss"] == 0xFFFFFFFF, "after the updates nothing is staged (%s)" % info)
check(card_file("SAROO/mcuapp_saroo.bin") == SAROO_APP and card_file("SAROO/ssfirm_saroo.bin") == SAROO_SS,
      "install.sh's *_saroo.bin files are untouched after both updates")
check(b"fw: /SAROO/mcuapp.bin replaced" in m.console, "the replace is logged")
after = bytes(m.sd)

# A second update over an existing .bak (f_rename never overwrites): .bak becomes the previous file.
power_on(after)
ss(MC_HELLO)
fat = Fat(bytearray(m.sd))
fat.put("SAROO/update/mcuapp.bin", app_new2)
power_on(fat.img)
ss(MC_HELLO)
ok, v = ss(MC_FW_UPDATE, 1, 60000)
check(ok and v == 0 and card_file("SAROO/mcuapp.bin") == app_new2 and card_file("SAROO/mcuapp.bak") == app_new,
      "a second update replaces the .bak with the previous file (%d)" % v)

# A cut between the renames, for ssfirm: no ssfirm.bin, a complete .new, the old file as .bak.
fw_boot(base_files, drop=("SAROO/ssfirm.bin",))
check(card_file("SAROO/ssfirm.bin") is None, "(setup) the card has no ssfirm.bin")
power_on(fw_card(dict(base_files, **{"SAROO/ssfirm.new": ss_new, "SAROO/ssfirm.bak": SSF}), drop=("SAROO/ssfirm.bin",)))
run_for(100)
check(card_file("SAROO/ssfirm.bin") == ss_new and card_file("SAROO/ssfirm.new") is None and card_file("SAROO/ssfirm.bak") == SSF,
      "cut between the renames: start-up puts the complete .new in place, .bak stays")
check(b"ssfirm.bin was missing" in m.console, "the recovery is logged")
loaded = bytes(sdram(0, 0x100))
check(loaded == ss_new[:0x100], "and that ssfirm is the one loaded into the cart SDRAM")
# ... and with only the .bak left (a cut after the first rename, before .new was needed).
power_on(fw_card(dict(base_files, **{"SAROO/ssfirm.bak": SSF}), drop=("SAROO/ssfirm.bin",)))
run_for(100)
check(card_file("SAROO/ssfirm.bin") == SSF, "ssfirm.bin missing with only a .bak: the .bak is put back")
# A present ssfirm.bin is never replaced by a leftover .new.
power_on(fw_card(dict(base_files, **{"SAROO/ssfirm.new": ss_new})))
run_for(100)
check(card_file("SAROO/ssfirm.bin") == SSF and card_file("SAROO/ssfirm.new") == ss_new, "a leftover .new beside a present ssfirm.bin is left alone")


# -- backup cart (firmware/fpga/SAVES.md, firmware/mcu/backup.c) --------------------------------
# The card image is read back from cart SDRAM (card byte k at 0x100000 + 2k + 1) and compared with
# bkmodel.py, a second implementation of the layout, and with what the BIOS wrote and read in
# Mednafen (SAVES.md, "Chain format"). The Saturn's writes are the fake FPGA's saturn_bk_write.
print("backup cart")
import bkmodel as K

BK_CTRL = 0x4000
BK_FOLDER = "SAROO/BACKUP/T-22222"
d_sonic, d_ring, d_big = pattern(100, 3), pattern(3000, 4), pattern(140000, 5)
FIX = [("SONIC001", "sonic", 1, 0x11223344, d_sonic), ("RING0002", "ring", 2, 0x11223345, d_ring),
       ("BIGDATA3", "big", 0, 0x11223346, d_big)]


def card_img():
    return sdram(0x100000, 0x100000)[1::2]


def bup_file(name, ext="BUP", folder=BK_FOLDER):
    return card_file("%s/%s.%s" % (folder, name, ext))


def fixture_files(saves=FIX):
    return {"%s/%s.BUP" % (BK_FOLDER, n): K.bup(n, c, lang, date, d) for n, c, lang, date, d in saves}


def model_card(saves):
    c = K.new_card(512, 1024)
    for n, cm, lang, date, d in saves:
        K.put_save(c, 512, n, cm, lang, date, d)
    return bytes(c)


def card_cfg(sd, *enable):
    """The card's saroocfg.txt lines mkfwdisc.py left commented, switched on."""
    sd = bytearray(sd)
    for line in enable:
        at = sd.find((";" + line).encode())
        assert at > 0, line
        sd[at] = ord(" ")
    return sd


def bk_on(sd, idx=2, old_fpga=False):
    """Power on from card image sd, menu up, mount game idx (Alpha 0, Test Game 1, Zeta 2)."""
    power_on(sd)
    f.bk_present = not old_fpga
    ss(MC_HELLO)
    ss(MC_LIST)
    ok, v = ss(MC_MOUNT, idx)
    run_for(50)
    return v


def saturn_set_card(new):
    """The Saturn stores whatever differs between the card now and new (bytes of the card image)."""
    cur = card_img()
    for k in range(len(new)):
        if cur[k] != new[k]:
            f.saturn_bk_write(k, new[k])


def loaded_saves():
    return {v[0]: v[4] for v in K.walk(bytearray(card_img()), 512).values()}


def console_count(text):
    run_for(20)
    return m.console.count(text)


zero1m = bytes(0x100000)
cfg_only = lambda *a: card_cfg(base, *a)

# backup = off is the default and changes nothing: no card, the old cart modes, FPGA registers untouched.
v = bk_on(base, 1)
check(v & ~MOUNT_VERIFY == 0x3000 | MOUNT_PACK, "no backup setting: Test Game mounts as before (%#x)" % v)
check(sdram(0x100000, 0x1000) == bytes(0x1000) and b"backup:" not in m.console and f.bk_writes == 0,
      "no backup setting: the card region is untouched, nothing logged, register 0x30 not written")
ok, v = ss(MC_MOUNT, 0)
run_for(50)
check(v == 0x2000 and b"backup: off (cart mode set)" in m.console and sdram(0x100000, 0x1000) == bytes(0x1000),
      "backup = cart with cart = 1m: the RAM cart wins, no card (%#x)" % v)
ss(MC_HELLO)
check(f.bk_writes == 0, "... and the menu return doesn't touch register 0x30")

# An old bitstream: 0x30 reads 0xffff. Saves stay off, with a log line, and nothing is flushed.
v = bk_on(base, 2, old_fpga=True)
check(v & ~MOUNT_VERIFY == 0x3000 | MOUNT_PACK and b"backup: off (old FPGA)" in m.console and sdram(0x100000, 0x1000) == bytes(0x1000),
      "old bitstream: Zeta keeps the 4 MB cart, no card, logged (%#x)" % v)
f.saturn_bk_write(0, 1)
ss(MC_HELLO)
check(f.bk_writes == 0 and f.bk_present is False and b"backup: wrote" not in m.console,
      "old bitstream: the menu return writes nothing to 0x30 and flushes nothing")

# Mount: an empty folder (a formatted card), mode 00 plus the backup bit for the menu to set.
v = bk_on(base, 2)
check(v & ~MOUNT_VERIFY == 0x0400 | MOUNT_PACK, "backup = cart: MC_MOUNT answers cart mode 00 + MOUNT_BACKUP (and MOUNT_PACK for Zeta's pack) (%#x)" % v)
check(card_img() == bytes(model_card([])) and b"T-22222: 0 saves" in m.console,
      "empty folder: the card is the formatted image (32 signatures, rest zero)")
check(not f.bk_dirty, "mount leaves the written flag clear")
ok, v = ss(MC_BOOT, BOOT_CART_F)
ok, v = ss(MC_HELLO)
check(ok and v == 0x0100 | 0x0002 | 0x0010, "the cart-boot hello after the mount: HELLO_GAME | HELLO_BACKUP, cart bits 0 (%#x)" % v)
ok, v = ss(MC_HELLO)
check(ok and v == 0x100, "and the next hello is the menu's (%#x)" % v)

# One save, then several including one whose block list spills into a second block (140000 bytes).
files1 = fixture_files(FIX[:1])
v = bk_on(fw_card(files1), 2)
check(card_img() == model_card(FIX[:1]), "one save: the card is bkmodel's image of it (block 2)")
w = K.walk(bytearray(card_img()), 512)
check(len(w) == 1 and w[2][4] == d_sonic and w[2][3] == 0x11223344 and w[2][2] == 1 and w[2][1] == "sonic",
      "one save: name, comment, language, date and data come out of the walk")
sd_fix = fw_card(fixture_files())
v = bk_on(sd_fix, 2)
img = card_img()
check(img == model_card(FIX), "three saves (1, 6 and 277 blocks, the last with a spilled block list): the card is bkmodel's image")
w = K.walk(bytearray(img), 512)
check(sorted(len(x[5]) for x in w.values()) == [1, 6, K.blocks_needed(512, 140000)] and K.blocks_needed(512, 140000) > 240,
      "...chains of %s blocks" % sorted(len(x[5]) for x in w.values()))
check(b"T-22222: 3 saves" in m.console and b"READ ONLY" not in m.console, "mount logged: 3 saves, not read only")
before = bytes(m.sd)

# Detect and flush: a save changed by the Saturn is written after the card has been quiet.
d_ring2 = d_ring[:200] + pattern(40, 9) + d_ring[240:]
sav2 = [FIX[0], ("RING0002", "ring", 2, 0x11223345, d_ring2), FIX[2]]
saturn_set_card(model_card(sav2))
check(f.bk_dirty and f.bk_cnt == 40, "(fake FPGA) a Saturn store sets the sticky flag and counts (%d stores)" % f.bk_cnt)
run_for(150)
check(bup_file("RING0002") == fixture_files()[BK_FOLDER + "/RING0002.BUP"] and bytes(m.sd) == before,
      "150 ms after the last store: not flushed yet")
f.saturn_bk_write(0x3FF00, 0)                 # a store to a free block's byte (value unchanged: still zero)
run_for(200)
check(bytes(m.sd) == before, "a further store restarts the quiet time (200 ms later: still not flushed)")
t0 = ms()
check(run_until(lambda: b"backup: wrote RING0002" in m.console, 2000), "flushed %.0f ms after the last store" % (ms() - t0))
run_for(50)
check(bup_file("RING0002") == K.bup("RING0002", "ring", 2, 0x11223345, d_ring2), "RING0002.BUP is the new save")
check(bup_file("RING0002", "bak") == K.bup("RING0002", "ring", 2, 0x11223345, d_ring), "RING0002.bak is the previous one")
check(bup_file("SONIC001") == fixture_files()[BK_FOLDER + "/SONIC001.BUP"] and bup_file("SONIC001", "bak") is None and
      bup_file("BIGDATA3", "bak") is None, "the unchanged saves are not touched, no .bak for them")
check(bup_file("RING0002", "tmp") is None and bup_file("FLUSH", "JNL") is None and not f.bk_dirty,
      "no .tmp and no journal left, written flag cleared")
n_wrote = console_count(b"backup: wrote")
run_for(1000)
check(console_count(b"backup: wrote") == n_wrote, "nothing more to write: no second flush")

# A new save (long name, written through LFN), and one removed: kept as .bak.
d_new = pattern(1200, 8)
sav3 = [FIX[0], sav2[1], FIX[2], ("NEWSAVE_123", "fresh", 3, 0x22334455, d_new)]
card3 = bytearray(card_img())
K.put_save(card3, 512, "NEWSAVE_123", "fresh", 3, 0x22334455, d_new)
saturn_set_card(bytes(card3))
ss(MC_HELLO)                                   # the menu return flushes without waiting
check(bup_file("NEWSAVE_123") == K.bup("NEWSAVE_123", "fresh", 3, 0x22334455, d_new), "a new save is written at the menu return")
card4 = bytearray(card3)
card4[2 * 512:2 * 512 + 4] = bytes(4)         # the BIOS removes a save by zeroing its first word
v = bk_on(bytes(m.sd), 2)
check(loaded_saves() == {n: d for n, _, _, _, d in sav3}, "(setup) the next mount loads all four saves")
saturn_set_card(bytes(card4))
ss(MC_HELLO)
check(bup_file("SONIC001") is None and bup_file("SONIC001", "bak") == K.bup("SONIC001", "sonic", 1, 0x11223344, d_sonic),
      "a save removed on the card: its file is kept as SONIC001.bak, not deleted")
check(bup_file("RING0002") is not None and bup_file("BIGDATA3") is not None, "the other saves stay")
card_before_clear = bytes(m.sd)

# Menu return after the game is gone: nothing more is flushed, the card is off.
v = bk_on(bytes(m.sd), 2)
ss(MC_HELLO)
n_wrote = console_count(b"backup: wrote")
f.saturn_bk_write(0x4000, 0x55)
run_for(1000)
ss(MC_HELLO)
check(console_count(b"backup: wrote") == n_wrote, "with no game mounted (after the menu return) Saturn stores aren't flushed")

# Things the walker doesn't understand are left alone, never deleted or overwritten.
v = bk_on(fw_card(fixture_files()), 2)
cur = bytearray(card_img())
# RING0002's block list: point its second entry outside the card
first = [b for b, x in K.walk(bytearray(cur), 512).items() if x[0] == "RING0002"][0]
cur[first * 512 + 0x24] = 0xFF
cur[first * 512 + 0x25] = 0xFF
saturn_set_card(bytes(cur))
sd_now = bytes(m.sd)
ss(MC_HELLO)
check(bup_file("RING0002") == fixture_files()[BK_FOLDER + "/RING0002.BUP"] and bup_file("RING0002", "bak") is None,
      "a save whose chain is broken (entry past the card): its file is left alone, not flushed, not removed")
check(b"RING0002 unreadable, left alone" in m.console, "... and the log says so")
# Formatting the card by the BIOS (zeros and the signature) removes every save: all kept as .bak.
v = bk_on(fw_card(fixture_files(FIX[:2])), 2)
saturn_set_card(model_card([]))
ss(MC_HELLO)
check(bup_file("SONIC001") is None and bup_file("RING0002") is None and
      bup_file("SONIC001", "bak") is not None and bup_file("RING0002", "bak") is not None,
      "the card formatted by the BIOS: every save kept as .bak")
# A card that lost its signature (not a BIOS format) must never delete anything.
v = bk_on(fw_card(fixture_files(FIX[:2])), 2)
for k in range(0, 512):
    f.saturn_bk_write(k, 0)
sd_now = ls(BK_FOLDER)
ss(MC_HELLO)
check(ls(BK_FOLDER) == sd_now and len(sd_now) == 2 and console_count(b"backup: not flushed (card not formatted)") == 1,
      "no format signature on the card: nothing flushed, the save folder is byte for byte unchanged")

# A file that isn't a save of its own name, a duplicate and a bad header are left alone at mount.
junk = dict(fixture_files(FIX[:1]))
junk[BK_FOLDER + "/OTHER.BUP"] = K.bup("SONIC001", "dup", 0, 0, b"dup")           # same save name as SONIC001
junk[BK_FOLDER + "/BADMAGIC.BUP"] = b"Xmem" + bytes(60) + b"abc"
junk[BK_FOLDER + "/WRONGNM.BUP"] = K.bup("SOMETHING", "x", 0, 0, b"abc")          # name differs from its file's
junk[BK_FOLDER + "/NOTES.TXT"] = b"not a save"
sdj = fw_card(junk)
v = bk_on(sdj, 2)
check(loaded_saves() == {"SONIC001": d_sonic} and b"READ ONLY" not in m.console,
      "duplicate, bad-magic and misnamed files are not loaded (and the folder is not read only)")
saturn_set_card(model_card([("SONIC001", "sonic", 1, 0x11223344, d_sonic[:50] + pattern(50, 1))]))
ss(MC_HELLO)
fat = Fat(bytearray(m.sd))
check(fat.get(BK_FOLDER + "/OTHER.BUP") == junk[BK_FOLDER + "/OTHER.BUP"] and
      fat.get(BK_FOLDER + "/BADMAGIC.BUP") == junk[BK_FOLDER + "/BADMAGIC.BUP"] and
      fat.get(BK_FOLDER + "/WRONGNM.BUP") == junk[BK_FOLDER + "/WRONGNM.BUP"] and
      fat.get(BK_FOLDER + "/NOTES.TXT") == b"not a save",
      "...and a flush leaves them byte for byte as they were")

# Read only: a folder that fails to load (a save with a cut cluster chain) is never flushed.
bad_sav = K.bup("BADCHAIN", "bad", 0, 0, pattern(20000, 2))
fatb = Fat(bytearray(fw_card(fixture_files(FIX[:2]))))
fatb.put(BK_FOLDER + "/BADCHAIN.BUP", bad_sav)
c0, nm = fatb.walk(BK_FOLDER + "/BADCHAIN.BUP")
e = fatb.find(c0, nm)
fc = (struct.unpack_from("<H", fatb.img, e + 20)[0] << 16) | struct.unpack_from("<H", fatb.img, e + 26)[0]
assert len(list(fatb.chain(fc))) > 2
fatb.setnxt(fc, 0x0FFFFFFF)                    # the chain ends after one cluster, the size says more
v = bk_on(fatb.img, 2)
check(b"READ ONLY" in m.console and v & ~MOUNT_VERIFY == 0x0400 | MOUNT_PACK, "a file that won't read: the folder is read only, the game still gets the card (%#x)" % v)
saturn_set_card(model_card([("SONIC001", "sonic", 1, 0x99, d_sonic)]))    # the game changes one save, deletes the rest
f.saturn_bk_write(0x5000, 1)
run_for(1000)
sd_now = ls(BK_FOLDER)
check(len(sd_now) == 3 and b"backup: wrote" not in m.console, "read only: the idle flush writes nothing")
ss(MC_HELLO)
check(ls(BK_FOLDER) == sd_now and console_count(b"backup: not flushed (read only)") == 1,
      "read only: the menu return flushes nothing, the save folder is byte for byte unchanged")

# A folder that doesn't open (its directory cluster out of range) is read only too.
fatf = Fat(bytearray(fw_card(fixture_files(FIX[:1]))))
cb, nb = fatf.walk(BK_FOLDER)
eb = fatf.find(cb, nb)
struct.pack_into("<HH", fatf.img, eb + 20, 0x0FFF, 0xFFF0)
v = bk_on(fatf.img, 2)
check(b"READ ONLY" in m.console and v & ~MOUNT_VERIFY == 0x0400 | MOUNT_PACK, "a folder that fails to open: read only (%#x)" % v)
saturn_set_card(model_card([]))
ss(MC_HELLO)
check(console_count(b"backup: not flushed (read only)") == 1 and b"backup: wrote" not in m.console and b"removed" not in m.console,
      "... nothing flushed, nothing removed")

# Global switch: backup = cart under [global] is on for a game with no setting, and a game's own off wins.
v = bk_on(cfg_only("backup = cart"), 1)
check(v & ~MOUNT_VERIFY == 0x0400 | MOUNT_PACK, "[global] backup = cart: Test Game gets the card (%#x)" % v)
ok, v = ss(MC_MOUNT, 0)
check(v == 0x2000, "... except Alpha, whose explicit cart = 1m wins (%#x)" % v)
v = bk_on(cfg_only("backup = cart", "backup = off"), 1)
check(v & ~MOUNT_VERIFY == 0x3000 | MOUNT_PACK, "[global] on, [T-99999] backup = off: the game's own setting wins (%#x)" % v)
# the first flush creates the game's folder
v = bk_on(cfg_only("backup = cart"), 1)
saturn_set_card(model_card([FIX[0]]))
ss(MC_HELLO)
check(card_file("SAROO/BACKUP/T-99999/SONIC001.BUP") == K.bup("SONIC001", "sonic", 1, 0x11223344, d_sonic),
      "the folder of a game that had none is created by the first flush")

# Streaming: no flush while data sectors are being read (the SD card is the disc), then it follows.
v = bk_on(card_cfg(base, "backup = cart"), 1)
ok, v = ss(MC_BOOT, 0)
run_for(300)
f.saturn_clear_hirq(0xFFFF)
while status()[0] == 0:
    run_for(10)
cdc("init", [0x0401, 0, 0, 0x040F], quiet=True)
cdc("reset_selector", [0x48FC, 0, 0, 0], quiet=True)
cdc("set_cdev", [0x3000, 0, 0, 0], quiet=True)
cdc("play data", play_fad(150, 4000), quiet=True)
run_for(100)
saturn_set_card(model_card([FIX[0]]))
for _ in range(75):                            # the Saturn takes what arrives: the drive never parks on a full buffer
    run_for(20)
    cdc("reset_selector", [0x48FC, 0, 0, 0], quiet=True)
check(card_file("SAROO/BACKUP/T-99999/SONIC001.BUP") is None and not wait_hirq(0x10000, 1) and f.bk_dirty,
      "data sectors streaming: the idle flush waits (nothing on the SD card after 1.5 s)")
cdc("pause", [0x11FF, 0xFFFF, 0, 0], quiet=True)
run_for(1500)
check(card_file("SAROO/BACKUP/T-99999/SONIC001.BUP") == K.bup("SONIC001", "sonic", 1, 0x11223344, d_sonic),
      "the drive paused: the flush runs after the quiet time")

# A buffer full of data the Saturn doesn't take parks the drive (BFUL): it reads nothing then, so the flush isn't deferred.
v = bk_on(card_cfg(base, "backup = cart"), 1)
ok, v = ss(MC_BOOT, 0)
run_for(300)
f.saturn_clear_hirq(0xFFFF)
while status()[0] == 0:
    run_for(10)
cdc("init", [0x0401, 0, 0, 0x040F], quiet=True)
cdc("reset_selector", [0x48FC, 0, 0, 0], quiet=True)
cdc("set_cdev", [0x3000, 0, 0, 0], quiet=True)
cdc("play data", play_fad(150, 4000), quiet=True)
bful = wait_hirq(0x0008, 30000)
run_for(100)
saturn_set_card(model_card([FIX[0]]))
run_for(1500)
check(bful and card_file("SAROO/BACKUP/T-99999/SONIC001.BUP") == K.bup("SONIC001", "sonic", 1, 0x11223344, d_sonic),
      "the buffer is full and the drive parked (BFUL): the idle flush runs (bful=%s)" % bful)

# A save the stock BIOS wrote itself (Mednafen, Memory Manager "Copy Item to Cartridge" of an internal 3000-byte
# save; blocks 0-7 of the cartridge, kept in bios_copy_chain.bin: only the save's synthetic bytes, no BIOS code).
bios_card = open(os.path.join(HERE, "bios_copy_chain.bin"), "rb").read()
v = bk_on(base, 2)
saturn_set_card(bios_card + bytes(0x80000 - len(bios_card)))
ss(MC_HELLO)
check(bup_file("BIGSAVE0001") == K.bup("BIGSAVE0001", "big one", 2, 0x12345678, pattern(3000, 1)),
      "a chain the BIOS wrote (6 blocks, 3000 bytes): the flush exports it as the same data in a .BUP")
v = bk_on(bytes(m.sd), 2)
check(loaded_saves() == {"BIGSAVE0001": pattern(3000, 1)} and card_img()[:8 * 512] == bios_card,
      "...and loading that .BUP back builds the BIOS's own block layout byte for byte")

# A long file name in the game's folder must not hurt the mount (it can't be ours), and the saves still load.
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


fatl = Fat(bytearray(fw_card(fixture_files(FIX[:1]))))
put_long(fatl, BK_FOLDER + "/x", b"A" * 700, "L" * 100 + ".BUP", "LONGA~1.BUP")
put_long(fatl, BK_FOLDER + "/x", b"B" * 700, "M" * 40 + ".bup", "LONGB~1.BUP")
v = bk_on(fatl.img, 2)
check(loaded_saves() == {"SONIC001": d_sonic} and b"1 saves" in m.console and v & ~MOUNT_VERIFY == 0x0400 | MOUNT_PACK,
      "long file names (104 and 44 characters) in the game's folder: the mount survives, the real save loads (%#x)" % v)
saturn_set_card(model_card([("SONIC001", "sonic", 1, 0x11223344, d_sonic[:50] + pattern(50, 1))]))
ss(MC_HELLO)
check(card_file(BK_FOLDER + "/" + "L" * 100 + ".BUP") == b"A" * 700 and b"backup: wrote SONIC001" in m.console,
      "...and a flush still works, the long-named files are untouched")


# Names that FAT folds together (A B and A_B, Abc and ABC) are separate saves with separate files.
def clash_saves(extra=()):
    c = K.new_card(512, 1024)
    for n, cm, lang, date, d in CLASH + list(extra):
        K.put_save(c, 512, n, cm, lang, date, d)
    return bytes(c)


CLASH = [("A B", "ab", 0, 1, pattern(300, 1)), ("A_B", "a_b", 0, 2, pattern(700, 2)),
         ("Abc", "abc", 0, 3, pattern(100, 3)), ("ABC", "ABC", 0, 4, pattern(900, 4))]
v = bk_on(base, 2)
saturn_set_card(clash_saves())
ss(MC_HELLO)
names = ls(BK_FOLDER)
check(len(names) == 4 and sorted(names.values(), key=len) == sorted((K.bup(n, c, l, dt, d) for n, c, l, dt, d in CLASH), key=len),
      "A B / A_B / Abc / ABC: four files, one per save (%s)" % sorted(names))
v = bk_on(bytes(m.sd), 2)
check(loaded_saves() == {n: d for n, _, _, _, d in CLASH}, "...and they all load back by their real names")
sd_clash = ls(BK_FOLDER)
n_wrote = console_count(b"backup: wrote")
saturn_set_card(clash_saves())
f.saturn_bk_write(0x6000, 0)
ss(MC_HELLO)
check(console_count(b"backup: wrote") == n_wrote and ls(BK_FOLDER) == sd_clash, "...an unchanged flush rewrites nothing and makes no .bak")
CLASH[1] = ("A_B", "a_b", 0, 5, pattern(700, 7))
v = bk_on(bytes(m.sd), 2)
saturn_set_card(clash_saves())
ss(MC_HELLO)
now_c = ls(BK_FOLDER)
check(sum(k.endswith(".BAK") for k in now_c) == 1 and sorted(v for k, v in now_c.items() if not k.endswith(".BAK")) ==
      sorted(K.bup(n, c, l, dt, d) for n, c, l, dt, d in CLASH), "a change to one of them replaces only its own file")
v = bk_on(bytes(m.sd), 2)
saturn_set_card(model_card([CLASH[0], CLASH[2], CLASH[3]]))
ss(MC_HELLO)
v = bk_on(bytes(m.sd), 2)
check(loaded_saves() == {n: d for n, _, _, _, d in (CLASH[0], CLASH[2], CLASH[3])},
      "removing A_B leaves A B, Abc and ABC as they were")

# A file load_file left alone is never overwritten or moved: the game's save of that name goes to another file.
bad_size = K.bup("SONIC001", "odd", 0, 9, d_sonic) + b"!"
junk = {BK_FOLDER + "/SONIC001.BUP": bad_size}
v = bk_on(fw_card(junk), 2)
check(loaded_saves() == {} and b"SONIC001.BUP left alone" in m.console, "a wrong-sized SONIC001.BUP is left alone at mount")
saturn_set_card(model_card([FIX[0]]))
ss(MC_HELLO)
fl = ls(BK_FOLDER)
check(fl.get("SONIC001.BUP") == bad_size and K.bup("SONIC001", "sonic", 1, 0x11223344, d_sonic) in fl.values() and
      not any(k.endswith(".BAK") for k in fl), "the game's SONIC001 is saved under another name, the odd file stays as it was")
v = bk_on(bytes(m.sd), 2)
saturn_set_card(model_card([("SONIC001", "sonic", 1, 0x11223344, d_sonic[:50] + pattern(50, 1))]))
ss(MC_HELLO)
v = bk_on(bytes(m.sd), 2)
saturn_set_card(model_card([]))
ss(MC_HELLO)
fl = ls(BK_FOLDER)
check(fl.get("SONIC001.BUP") == bad_size and sum(k.endswith(".BUP") for k in fl) == 1 and len(fl) == 2,
      "...through a later change and a removal too (%s)" % sorted(fl))

# Power cuts: every sector write of a flush is a possible cut. After each, the card must mount, and the save
# must be whole, old or new.
print("backup cart: power cuts")
SAV_A = FIX[:2]
sd_a = fw_card(fixture_files(SAV_A))


def cut_run(sd, mutate, cut):
    bk_on(sd, 2)
    mutate()
    m.sd_nwr = 0
    m.sd_cut = cut
    ss(MC_HELLO, timeout=20000)
    run_for(30)
    return bytes(m.sd), m.sd_nwr


def sweep(name, sd, new_card, ok_states, extra=None):
    """Cut the flush at every sector write; check each remount against the allowed sets of saves."""
    _, total = cut_run(sd, lambda: saturn_set_card(new_card), None)
    bad, jnl = [], 0
    for k in range(1, total + 2):
        img, _ = cut_run(sd, lambda: saturn_set_card(new_card), k)
        bk_on(img, 2)
        got = loaded_saves()
        okk = any(got == st for st in ok_states) and b"READ ONLY" not in m.console
        if extra:
            okk = okk and extra(img, got)
        if not okk:
            bad.append((k, sorted((n, len(d)) for n, d in got.items())))
        jnl += bup_file("FLUSH", "JNL") is not None
    check(not bad, "%s: %d cut points, every remount has old or new whole (bad: %s)" % (name, total + 1, bad[:3]))
    check(jnl == 0, "%s: a remount always clears the journal" % name)
    return total


old_set = {n: d for n, _, _, _, d in SAV_A}
sweep("changed save", sd_a, model_card([SAV_A[0], ("RING0002", "ring", 2, 0x11223345, d_ring2)]),
      [old_set, dict(old_set, RING0002=d_ring2)])
d_new2 = pattern(900, 6)
card_new = bytearray(model_card(SAV_A))
K.put_save(card_new, 512, "NEWSAV02", "n", 0, 7, d_new2)
sweep("new save", sd_a, bytes(card_new), [old_set, dict(old_set, NEWSAV02=d_new2)])
card_del = bytearray(model_card(SAV_A))
card_del[2 * 512:2 * 512 + 4] = bytes(4)


def del_ok(img, got):
    if "SONIC001" in got:
        return True
    return Fat(bytearray(img)).get(BK_FOLDER + "/SONIC001.bak") == K.bup("SONIC001", "sonic", 1, 0x11223344, d_sonic)


sweep("removed save", sd_a, bytes(card_del), [old_set, {"RING0002": d_ring}], del_ok)

# The recovery rules themselves, from hand-made states.
print("backup cart: recovery")
old_b = K.bup("RING0002", "ring", 2, 0x11223345, d_ring)
new_b = K.bup("RING0002", "ring", 2, 0x11223345, d_ring2)
other = K.bup("SONIC001", "sonic", 1, 0x11223344, d_sonic)


def recover_case(what, files, drop, want_live, want_loaded, tmp_left=False):
    sd = fw_card(files, drop=drop)
    bk_on(sd, 2)
    got = loaded_saves()
    live = Fat(bytearray(m.sd))
    check(live.get(BK_FOLDER + "/RING0002.BUP") == want_live and got.get("RING0002") == want_loaded and
          (live.get(BK_FOLDER + "/RING0002.tmp") is not None) == tmp_left and live.get(BK_FOLDER + "/FLUSH.JNL") is None,
          "recovery, %s: RING0002.BUP is %s, journal gone%s" % (what, "the new save" if want_live == new_b else "the old save",
                                                                  ", the partial .tmp is neither loaded nor used" if tmp_left else " and .tmp consumed"))
    return live


F = BK_FOLDER
jn = b"RING0002\n"
live = recover_case("cut before the first rename (old live, new .tmp)",
                    {F + "/SONIC001.BUP": other, F + "/RING0002.BUP": old_b, F + "/RING0002.tmp": new_b, F + "/FLUSH.JNL": jn}, (),
                    new_b, d_ring2)
check(live.get(F + "/RING0002.bak") == old_b, "... and the old save is the .bak")
live = recover_case("cut between the renames (no live file, old .bak, new .tmp)",
                    {F + "/SONIC001.BUP": other, F + "/RING0002.bak": old_b, F + "/RING0002.tmp": new_b, F + "/FLUSH.JNL": jn}, (),
                    new_b, d_ring2)
check(live.get(F + "/RING0002.bak") == old_b, "... .bak kept")
recover_case("cut after the last rename (journal left)",
             {F + "/SONIC001.BUP": other, F + "/RING0002.BUP": new_b, F + "/RING0002.bak": old_b, F + "/FLUSH.JNL": jn}, (),
             new_b, d_ring2)
recover_case("a removal cut after the move (no live file, no .tmp: roll back)",
             {F + "/SONIC001.BUP": other, F + "/RING0002.bak": old_b, F + "/FLUSH.JNL": jn}, (), old_b, d_ring)
recover_case("a half-written journal (no newline) names nothing",
             {F + "/SONIC001.BUP": other, F + "/RING0002.BUP": old_b, F + "/RING0002.tmp": new_b[:100], F + "/FLUSH.JNL": b"RING00"}, (),
             old_b, d_ring, tmp_left=True)
recover_case("a stale partial .tmp with no journal is ignored",
             {F + "/SONIC001.BUP": other, F + "/RING0002.BUP": old_b, F + "/RING0002.tmp": new_b[:100]}, (),
             old_b, d_ring, tmp_left=True)


# A cut in the middle of write_tmp leaves a partial .tmp. Then the game deletes that save and the delete is cut
# too: the partial must never be promoted (the old save comes back or is the .bak).
print("backup cart: stale .tmp")
sd_stale = fw_card({F + "/SONIC001.BUP": other, F + "/RING0002.BUP": old_b, F + "/RING0002.tmp": new_b[:1500]})


def stale_ok(img, got):
    fat = Fat(bytearray(m.sd))                # after the remount, which runs recover()
    live = fat.get(F + "/RING0002.BUP")
    return live in (None, old_b) and (live is not None or fat.get(F + "/RING0002.bak") == old_b)


sweep("removed save with a stale partial .tmp", sd_stale, model_card([FIX[0]]), [{"SONIC001": d_sonic}, old_set], stale_ok)


# -- Manage saves (MC_MANAGER): the card from /SAROO/BACKUP/CONSOLE with no game --
print("manage saves")
CON = "SAROO/BACKUP/CONSOLE"
con_files = {"%s/%s.BUP" % (CON, n): K.bup(n, c, lang, date, d) for n, c, lang, date, d in FIX[:2]}
sd_plain = bytes(fw_card(con_files))
sd_con = sd_plain.replace(b";autostart = last", b" autostart = last", 1)
check(sd_con != sd_plain, "(setup) the card has autostart = last switched on")


def sar_files():
    """The files directly in /SAROO (collections file, autostart marker ...), without the boot log."""
    return {k: v for k, v in ls("SAROO").items() if not k.upper().startswith("FW_BOO")}


power_on(sd_con)
ok, v = ss(MC_HELLO)
check(ok and v == 0x101 | HELLO_AUTO, "(setup) the cold hello arms autostart (%#x)" % v)
f.bk_present = True
ss(MC_LIST)
ok, v = ss(MC_MOUNT, 2)                          # a game with a pack, mounted and booted once, then the menu again
ss(MC_PACK)
ok, v = ss(MC_BOOT, 0)
run_for(50)
ss(MC_HELLO)
sar0 = sar_files()
packs0, mounts0 = console_count(b"menu: pack check"), console_count(b"menu: mounted")
card0, w0 = card_img(), f.bk_writes              # Zeta's card, still in SDRAM
ok, v = ss(MC_MANAGER, 0)
check(ok and v == 0 and card_img() == card0 and f.bk_writes == w0, "probe: 0 with the bitstream, nothing mounted or written (%d)" % v)
ok, v = ss(MC_MANAGER, 1)
run_for(50)
check(ok and v == 0x0400, "mount: mode 00 + MOUNT_BACKUP, no pack or cart-boot bits (%#x)" % v)
check(card_img() == model_card(FIX[:2]) and b"BACKUP/CONSOLE: 2 saves" in m.console,
      "the card is bkmodel's image of the two saves in /SAROO/BACKUP/CONSOLE")
check(not f.bk_dirty, "mount leaves the written flag clear")
ok, v = ss(MC_BOOT, 0)                           # the menu's boot stub: no flags, no game
run_for(50)
check(ok and v == 0 and b"menu: boot image" in m.console, "the handover is an image boot with no flags (%d)" % v)
check(console_count(b"menu: pack check") == packs0 and console_count(b"menu: mounted") == mounts0,
      "the handover runs no pack check and mounts no game")
t0 = ms()
while status()[0] == 0 and ms() - t0 < 1000:
    run_for(10)
st = status()[0]
check(st == 7, "the emulated CD block reports NODISC (%s)" % STATUS.get(st, st))

# Load and flush in that folder: a change is written after the quiet time, the old file kept as .bak.
d_ring3 = d_ring[:100] + pattern(30, 11) + d_ring[130:]
saturn_set_card(model_card([FIX[0], ("RING0002", "ring", 2, 0x11223345, d_ring3)]))
check(run_until(lambda: b"backup: wrote RING0002" in m.console, 2000), "flushed after the quiet time")
run_for(50)
check(bup_file("RING0002", "BUP", CON) == K.bup("RING0002", "ring", 2, 0x11223345, d_ring3) and
      bup_file("RING0002", "bak", CON) == K.bup("RING0002", "ring", 2, 0x11223345, d_ring) and
      bup_file("RING0002", "tmp", CON) is None and bup_file("FLUSH", "JNL", CON) is None,
      "RING0002.BUP in CONSOLE is the new save, the old one is .bak, no .tmp or journal")
check(bup_file("SONIC001", "BUP", CON) == con_files[CON + "/SONIC001.BUP"] and bup_file("SONIC001", "bak", CON) is None,
      "the unchanged save is not touched")
# A save the Manager copies in is written under its BIOS name; one it removes is kept as .bak.
d_cp = pattern(900, 13)
cp = bytearray(card_img())
K.put_save(cp, 512, "COPIED_GAME", "from ram", 1, 0x33445566, d_cp)
cp[2 * 512:2 * 512 + 4] = bytes(4)               # SONIC001 removed on the card
saturn_set_card(bytes(cp))
ok, v = ss(MC_HELLO)                             # the user's Reset: flushes at once, card off
check(ok and v == 0x100, "Reset: a plain hello, not cold, no HELLO_GAME, no HELLO_AUTO (%#x)" % v)
check(bup_file("COPIED_GAME", "BUP", CON) == K.bup("COPIED_GAME", "from ram", 1, 0x33445566, d_cp),
      "a save copied in is written at the Reset under its BIOS name")
check(bup_file("SONIC001", "BUP", CON) is None and bup_file("SONIC001", "bak", CON) is not None,
      "a save removed in the Manager is kept as .bak")
n_wrote = console_count(b"backup: wrote")
f.saturn_bk_write(0x4000, 0x55)
run_for(1000)
check(console_count(b"backup: wrote") == n_wrote, "after the Reset the card is off: later stores aren't flushed")
check(sar_files() == sar0 and console_count(b"menu: mounted") == mounts0 and b"autostart: marker" not in m.console,
      "Recent, the autostart marker and the rest of /SAROO are as before the Manager (%s)" % sorted(sar_files()))
ok, v = ss(MC_HELLO)
check(ok and v == 0x100, "a second hello is plain too (%#x)" % v)

# Old bitstream: refused, nothing mounted or written. An unknown command answers -1 (what the menu reads as an old MCU).
power_on(sd_con)
f.bk_present = False
ss(MC_HELLO)
w0 = f.bk_writes
ok, v = ss(MC_MANAGER, 0)
ok2, v2 = ss(MC_MANAGER, 1)
check(ok and ok2 and v == -2 and v2 == -2 and sdram(0x100000, 0x1000) == bytes(0x1000) and f.bk_writes == w0,
      "old bitstream: probe and mount answer -2, no card, register 0x30 not written (%d, %d)" % (v, v2))
ok, v = ss(0x01ff)
check(ok and v == -1, "a command the MCU doesn't know answers -1 (%d)" % v)

# -- Global system-memory setting and slots of /SAROO/SS_SAVE.BIN --
print("emulated system memory")
MC_SYSTEM_SAVE, MC_DISC_SAVE, MC_SV_FLUSH = 0x0116, 0x0117, 0x0114
SD_SETTING = "SAROO/sdsave.on"
HELLO_SAVEMEM, MOUNT_CARTBOOT = 0x20, 0x4000
SVF, SLOT = "SAROO/SS_SAVE.BIN", 0x10000


def sv_saves():
    return sdram(0xA2004, 1)[0]


def sv_file(entries):
    """A SAROO save file: entries is a list of (16-byte id, slot contents)."""
    b = bytearray(SLOT * (len(entries) + 1))
    b[:15] = b"Saroo Save File"
    for i, (e, d) in enumerate(entries):
        b[16 * (i + 1):16 * (i + 2)] = e
        b[SLOT * (i + 1):SLOT * (i + 1) + len(d)] = d
    return bytes(b)


power_on(fw_card({}))
ss(MC_HELLO)
ok, v = ss(MC_UI_CONFIG, 0xffff)
check(ok and v == 0x058f, "UI settings default to all tabs, safe-area margins, and menu on CD")
power_on(fw_card({"SAROO/ui.cfg": b"\x00\x00\x00"}))
ss(MC_HELLO)
ok, v = ss(MC_UI_CONFIG, 0xffff)
check(ok and v == 0x058f, "malformed UI config falls back to safe defaults")
power_on(fw_card({}))
ss(MC_HELLO)
ok, v = ss(MC_UI_CONFIG, 0x0235)
check(ok and v == 0x0235 and sd_file("SAROO/ui.cfg") == bytes((0x35, 0x02, 0, 1)),
      "UI config is packed into one persistent versioned four-byte file")
ok, v = ss(MC_UI_CONFIG, 0x0200)
check(ok and v == -2, "UI config refuses an empty tab mask")
ok, v = ss(MC_UI_LASTTAB, 2)
ok2, v2 = ss(MC_UI_LASTTAB, 0xffff)
check(ok and v == 2 and ok2 and v2 == 2 and sd_file("SAROO/ui.cfg") == bytes((0x35, 0x02, 2, 1)),
      "last tab is persisted only when it changes")
power_on(bytes(m.sd))
ss(MC_HELLO)
ok, v = ss(MC_UI_CONFIG, 0xffff)
ok2, v2 = ss(MC_UI_LASTTAB, 0xffff)
check(ok and v == 0x0235 and ok2 and v2 == 2, "UI config and last tab survive power-on")
power_on(fw_card({"SAROO/ui.cfg": bytes((0x81, 0x02, 3))}))
ss(MC_HELLO)
ok, v = ss(MC_UI_CONFIG, 0xffff)
check(ok and v == 0x0781, "old UI preferences keep startup behavior and gain CD visibility and combined safe area")
ok, v = ss(MC_UI_CONFIG, 0x0c00)
ok2, v2 = ss(MC_UI_LASTTAB, 4)
check(ok and v == 0x0c00 and ok2 and v2 == 4, "CD can be the only visible tab, fixed default, and last-used tab")
power_on(bytes(m.sd))
ss(MC_HELLO)
ok, v = ss(MC_UI_CONFIG, 0xffff)
ok2, v2 = ss(MC_UI_LASTTAB, 0xffff)
check(ok and v == 0x0c00 and ok2 and v2 == 4, "CD-only visibility and default survive power-on")
ss(MC_LIST)
v, t = tp_list(2, menu=False)
sv_id = t["id"]
key = sv_id.encode().ljust(10) + b"V1.000"
other = bytes(range(256)) * 256
mine = bytes((i * 3) & 255 for i in range(SLOT))
sd_sv = fw_card({SVF: sv_file([(b"GS-9013   V1.000", other), (key, mine)])})
power_on(sd_sv)
ss(MC_HELLO)
ss(MC_LIST)
v, t = tp_list(2, menu=False)
check(v == 0 and sv_saves() == 0, "a game starts on console memory (%d, %d)" % (v, sv_saves()))
ok, v = ss(MC_SYSTEM_SAVE, 3)
check(ok and v == -2, "invalid global setting is refused (%d)" % v)
ok, v = ss(MC_SYSTEM_SAVE, 2)
check(ok and v == 0, "global setting defaults to console (%d)" % v)
ok, v = ss(MC_GAME_SAVE, 2 | (3 << 9))
check(ok and v == 0, "a game inherits the global system-memory setting")
ok, v = ss(MC_GAME_SAVE, 2 | (2 << 9))
ok2, v2 = ss(MC_GAME_SAVE, 2 | (3 << 9))
check(ok and v == 0 and ok2 and v2 == 2 and sd_file("SAROO/SDSAVE/" + sv_id) == b"",
      "per-game SD override is persisted and queryable")
tp_list(2)
check(sdram(0xA2004, 2) == bytes((1, 2)), "picker reports effective SD saves and the SD override")
ok, v = ss(MC_GAME_SAVE, 2 | (1 << 9))
ok2, v2 = ss(MC_GAME_SAVE, 2 | (3 << 9))
check(ok and v == 0 and ok2 and v2 == 1 and sd_file("SAROO/SYSAVE/" + sv_id) == b"" and
      sd_file("SAROO/SDSAVE/" + sv_id) is None,
      "per-game system override replaces SD override")
ok, v = ss(MC_GAME_SAVE, 2)
ok2, v2 = ss(MC_GAME_SAVE, 2 | (3 << 9))
check(ok and v == 0 and ok2 and v2 == 0, "inherit removes the per-game override")
ok, v = ss(MC_MOUNT, 2)
check(ok and sdram(0x200000, SLOT) != mine, "no flag: mounted, slot not loaded")
ok, v = ss(MC_HELLO)
tp_list(2, menu=False)
ok, v = ss(MC_SYSTEM_SAVE, 1)
check(ok and v == 1 and sd_file(SD_SETTING) == b"", "global SD choice is persisted (%d)" % v)
tp_list(2)
check(sv_saves() == 1, "the panel shows SD card")
ok, v = ss(MC_MOUNT, 2)
check(ok and v >= 0 and v & MOUNT_CARTBOOT, "mount: boots through the cartridge (%#x)" % v)
check(sdram(0x200000, SLOT) == mine, "mount finds a stock SAROO slot and loads it")
ss(MC_PACK)
ok, v = ss(MC_BOOT, 4)
ok, v = ss(MC_HELLO)
check(ok and v & 2 and v & HELLO_SAVEMEM, "the game's hello asks for this boot (%#x)" % v)
chg = bytes(reversed(mine))
m.uc.mem_write(0x61200000, chg)
ok, v = ss(MC_SV_FLUSH)
d = sd_file(SVF)
check(ok and v == 0 and d[2 * SLOT:3 * SLOT] == chg, "flush writes the slot (%d)" % v)
check(d[SLOT:2 * SLOT] == other and d[:32] == sv_file([(b"GS-9013   V1.000", b"")])[:32] and len(d) == 3 * SLOT,
      "flush leaves the other slot, the list and the size alone")
ok, v = ss(MC_HELLO)
check(ok and not v & 2, "back at the menu: a plain hello (%#x)" % v)
ok, v = ss(MC_SV_FLUSH)
check(ok and v == -1 and sd_file(SVF)[2 * SLOT:3 * SLOT] == chg, "no game: flush refused (%d)" % v)
tp_list(2, menu=False)
ok, v = ss(MC_SYSTEM_SAVE, 0)
check(ok and v == 0 and sd_file(SD_SETTING) is None, "console choice removes the SD setting (%d)" % v)
ok, v = ss(MC_MOUNT, 2)
ss(MC_PACK)
ss(MC_BOOT, 4)
ok, v = ss(MC_HELLO)
check(ok and not v & HELLO_SAVEMEM, "flag off: the plain boot (%#x)" % v)

# The backup cart beside it: the library runs too, so the emulated card is mounted as well unless the
# game names a cart mode in saroocfg.txt or the bitstream lacks it.
MOUNT_BACKUP, HELLO_BACKUP = 0x0400, 0x10
FLAG = SD_SETTING


def sv_boot(files, present=True, cfg=None):
    """Power on a card with the flag and a slot, mount Zeta (index 2), boot it: (mount reply, hello)."""
    fl = dict(files)
    if cfg is not None:
        fl["SAROO/saroocfg.txt"] = cfg
    power_on(fw_card(fl))
    f.bk_present = present
    ss(MC_HELLO)
    ss(MC_LIST)
    ok, v = ss(MC_MOUNT, 2)
    ss(MC_PACK)
    ok2, v2 = ss(MC_BOOT, 4)
    ok3, h = ss(MC_HELLO)
    assert ok and ok2 and ok3
    return v, h


base_files = {SVF: sv_file([(key, mine)]), FLAG: b""}
v, h = sv_boot(base_files)
check(v >= 0 and v & MOUNT_BACKUP and v & MOUNT_CARTBOOT and not v & 0x3000,
      "flag + bitstream: mount replies MOUNT_BACKUP | MOUNT_CARTBOOT, cart bits clear (%#x)" % v)
check(h & 0x100 and h & 2 and h & HELLO_BACKUP and h & HELLO_SAVEMEM and not h & 0x3000,
      "... and the game's hello has HELLO_GAME, HELLO_BACKUP, HELLO_SAVEMEM (%#x)" % h)
check(sdram(0x200000, SLOT) == mine, "... the slot loads at 0x200000")
check(card_img() == model_card([]), "... an empty folder gives a formatted empty card")
chg2 = bytes(reversed(mine))
m.uc.mem_write(0x61200000, chg2)
ok, r = ss(MC_SV_FLUSH)
check(ok and r == 0 and sd_file(SVF)[SLOT:2 * SLOT] == chg2, "a flush still writes the slot while the card is mounted (%d)" % r)

one_bup = "%s/SONIC001.BUP" % BK_FOLDER
v, h = sv_boot({SVF: sv_file([(key, mine)]), FLAG: b"", one_bup: fixture_files(FIX[:1])[one_bup]})
check(v & MOUNT_BACKUP and h & HELLO_BACKUP and h & HELLO_SAVEMEM, "a save file in the folder: still both (%#x, %#x)" % (v, h))
check(card_img() == model_card(FIX[:1]), "... the save loads to the card, as bkmodel's image of it")
check(sdram(0x200000, SLOT) == mine, "... while the slot loads at 0x200000")
m.uc.mem_write(0x61200000, chg2)
ok, r = ss(MC_SV_FLUSH)
check(ok and r == 0 and sd_file(SVF)[SLOT:2 * SLOT] == chg2, "... a flush with a loaded card writes the slot (%d)" % r)

v, h = sv_boot(base_files, present=False)
check(v >= 0 and not v & MOUNT_BACKUP and v & MOUNT_CARTBOOT and v & 0x3000 == 0x3000,
      "no bitstream support: mount has no MOUNT_BACKUP and keeps cart 4M (%#x)" % v)
check(h & 2 and h & HELLO_SAVEMEM and not h & HELLO_BACKUP and h & 0x3000 == 0x3000,
      "... the hello has SAVEMEM, no BACKUP, cart 4M (%#x)" % h)
check(sdram(0x200000, SLOT) == mine, "... the slot still loads")

cfg0 = card_file("SAROO/saroocfg.txt")
sect = b"[T-22222]\nbackup = cart\n"
check(sect in cfg0, "(setup) Zeta's config section as mkfwdisc.py writes it")
v, h = sv_boot(base_files, cfg=cfg0.replace(sect, b"[T-22222]\ncart = 4m\n"))
check(v >= 0 and not v & MOUNT_BACKUP and v & MOUNT_CARTBOOT and v & 0x3000 == 0x3000,
      "cart = 4m in the game's section: no MOUNT_BACKUP, cart 4M (%#x)" % v)
check(h & HELLO_SAVEMEM and not h & HELLO_BACKUP and h & 0x3000 == 0x3000 and sdram(0x200000, SLOT) == mine,
      "... SAVEMEM stays, the slot loads, no BACKUP (%#x)" % h)

# A game with no slot: a new one after the last, and the same on a second mount.
power_on(fw_card({SVF: sv_file([(b"GS-9013   V1.000", other)]), SD_SETTING: b""}))
ss(MC_HELLO)
ss(MC_LIST)
m.uc.mem_write(0x61200000, b"\xaa" * 64)
ok, v = ss(MC_MOUNT, 2)
d = sd_file(SVF)
check(ok and v >= 0 and sdram(0x200000, 64) == bytes(64), "new slot: the image starts empty")
check(len(d) == 3 * SLOT and d[32:48].startswith(sv_id.encode()) and d[SLOT:2 * SLOT] == other, "new slot: list entry and an empty slot added")
m.uc.mem_write(0x61200000, b"SaroSave")
ss(MC_SV_FLUSH)
ss(MC_HELLO)
ok, v = ss(MC_MOUNT, 2)
d = sd_file(SVF)
check(sdram(0x200000, 8) == b"SaroSave" and len(d) == 3 * SLOT, "the second mount finds that slot")

# No file: made, with stock's magic. A file that isn't one: left alone, console memory.
power_on(fw_card({SD_SETTING: b""}, drop=[SVF]))
ss(MC_HELLO)
ss(MC_LIST)
ok, v = ss(MC_MOUNT, 2)
d = sd_file(SVF)
check(ok and v >= 0 and d[:16] == b"Saroo Save File\0" and len(d) == 2 * SLOT and d[16:32].startswith(sv_id.encode()), "no file: created")
bad = b"not a save file".ljust(SLOT, b"x")
power_on(fw_card({SVF: bad, SD_SETTING: b""}))
ss(MC_HELLO)
ss(MC_LIST)
ok, v = ss(MC_MOUNT, 2)
ss(MC_PACK)
ss(MC_BOOT, 4)
ok, v2 = ss(MC_HELLO)
check(ok and v >= 0 and not v2 & HELLO_SAVEMEM and sd_file(SVF) == bad, "a bad file: untouched, and the game boots on console memory (%#x)" % v2)

# Global preference survives power-on and applies without a per-game flag.
power_on(fw_card({SD_SETTING: b"", SVF: sv_file([(key, mine)])}))
ss(MC_HELLO)
ok, v = ss(MC_SYSTEM_SAVE, 2)
check(ok and v == 1, "global SD preference survives power-on")
ss(MC_LIST)
ok, v = ss(MC_MOUNT, 0)
ss(MC_BOOT, 4)
ok, h = ss(MC_HELLO)
check(ok and h & HELLO_SAVEMEM, "global SD applies to another game with no per-game flag")

# Physical discs use the same product-ID slot as SD images, with or without a pack.
ss(MC_HELLO)
ss(MC_BOOT, 3)  # BOOT_REAL_DISC | BOOT_LOADER, before preparing saves
m.uc.mem_write(0x610a0000, key)
ok, v = ss(MC_DISC_SAVE)
check(ok and v == 1 and sdram(0x200000, SLOT) == mine,
      "physical disc loads the existing image game's slot without a pack")
m.uc.mem_write(0x61200000, chg)
ok, v = ss(MC_SV_FLUSH)
check(ok and v == 0 and sd_file(SVF)[SLOT:2*SLOT] == chg,
      "physical-disc save flush persists to the same SD slot")
saved = bytes(m.sd)
power_on(saved)
ss(MC_HELLO)
ss(MC_BOOT, 3)
m.uc.mem_write(0x610a0000, key)
ok, v = ss(MC_DISC_SAVE)
check(ok and v == 1 and sdram(0x200000, SLOT) == chg,
      "physical-disc save reloads after a power cycle")
ok, v = ss(MC_SYSTEM_SAVE, 0)
check(ok and v == 0 and sd_file(SD_SETTING) is None, "console preference is persisted")
ss(MC_BOOT, 3)
before = sd_file(SVF)
m.uc.mem_write(0x610a0000, key)
ok, v = ss(MC_DISC_SAVE)
ok2, v2 = ss(MC_SV_FLUSH)
check(ok and v == 0 and ok2 and v2 == -1 and sd_file(SVF) == before,
      "console mode leaves SD saves alone and clears the old mount")
power_on(bytes(m.sd))
ok, v = ss(MC_SYSTEM_SAVE, 2)
check(ok and v == 0, "console preference survives power-on")

power_on(fw_card({SD_SETTING: b"", SVF: bad}))
ss(MC_HELLO)
ss(MC_BOOT, 3)
m.uc.mem_write(0x610a0000, key)
ok, v = ss(MC_DISC_SAVE)
ok2, v2 = ss(MC_SV_FLUSH)
check(ok and v == -3 and ok2 and v2 == -1 and sd_file(SVF) == bad,
      "physical-disc mount failure is reported and leaves malformed saves alone")

# Legacy per-game SD flags remain valid overrides of the global console choice.
power_on(fw_card({"SAROO/SDSAVE/" + sv_id: b""}))
ss(MC_HELLO)
ss(MC_LIST)
ok, v = ss(MC_MOUNT, 2)
ss(MC_BOOT, 4)
ok, h = ss(MC_HELLO)
check(ok and h & HELLO_SAVEMEM, "legacy per-game SD flag still overrides console mode")

# -- pack file names: <image name>.lang, <product>_<version>.lang, the picker's cap ----------
print("pack file names")
ZL = "SAROO/ISO/Zeta.lang"
zeta_fix = Fat(bytearray(base)).get(ZL)
check(zeta_fix is not None and zeta_fix[-32:] == pattern(32, 44), "the card has Zeta.lang (rebuild fw.img with mkfwdisc.py)")
zeta_fix = zeta_fix or bytes(64)


def zpack(seed):
    """Zeta's pack with another BLOB: the last section, which no checksum covers."""
    return zeta_fix[:-32] + pattern(32, seed)


def pack_boot(files=None, drop=()):
    fw_boot(files or {}, drop)
    ss(MC_LIST)


def last_loaded():
    run_for(50)
    c = bytes(m.console)
    return c[c.rindex(b"trans: loaded ") + 14:].split(b",")[0].decode() if b"trans: loaded " in c else None


pack_boot()
check(mount_pack(2) and last_loaded() == "/" + ZL and blob() == pattern(32, 44), "Zeta.lang next to Zeta.iso loads")
pack_boot(drop=[ZL])
check(not mount_pack(2) and last_loaded() is None, "without it: no MOUNT_PACK, nothing loads")
pack_boot({"SAROO/ISO/Zeta.lan": zpack(47), "SAROO/ISO/Zeta.txt": zpack(48)}, drop=[ZL])
check(not mount_pack(2) and last_loaded() is None, "a pack under another extension is not the adjacent pack")
v, t = tp_list(2)
check(v == 0 and t["packs"] == [], "nor listed (%s)" % t["packs"])
pack_boot({"SAROO/ISO/ZETA.LANG": zpack(49)}, drop=[ZL])
check(mount_pack(2) and blob() == pattern(32, 49), "the extension's case doesn't matter (%s)" % last_loaded())

# A saved choice names its file, extension included.
FR = "Zeta (fr).lang"
pack_boot({"SAROO/ISO/" + FR: zpack(46), "SAROO/trans.txt": b"Zeta.iso = sd:" + FR.encode() + b"\n"})
v, t = tp_list(2)
check(v == 0 and (TP_SD, FR) in t["packs"] and t["cur"] == 2 + t["packs"].index((TP_SD, FR)) and t["stale"] == 0,
      "a saved sd:<name>.lang choice is accepted and shown (%s cur %d)" % (t["packs"], t["cur"]))
check(mount_pack(2) and last_loaded() == "/SAROO/ISO/" + FR and blob() == pattern(32, 46), "and loads")

# The picker's cap: 18 packs match Zeta, 16 are listed. A saved choice past the cap takes the last slot.
more = {"SAROO/ISO/zeta_%02d.lang" % i: zpack(60 + i) for i in range(17)}
pack_boot(more)
v, t = tp_list(2)
check(v == 0 and t["n"] == 16 and t["capped"] and t["stale"] == 1 and t["cur"] == 0 and
      t["packs"] == [(TP_ADJ, "Zeta.lang")] + [(TP_SD, "zeta_%02d.lang" % i) for i in range(15)],
      "capped at 16, in the folder's order (n %d, %s ...)" % (t["n"], t["packs"][:2]))
pack_boot(dict(more, **{"SAROO/trans.txt": b"Zeta.iso = sd:zeta_16.lang\n"}))
v, t = tp_list(2)
check(v == 0 and t["n"] == 16 and t["capped"] and t["packs"][15] == (TP_SD, "zeta_16.lang") and t["cur"] == 17 and t["stale"] == 0,
      "a saved pack past the cap takes the last slot and is the current choice (%s cur %d)" % (t["packs"][15:], t["cur"]))
check(mount_pack(2) and blob() == pattern(32, 76), "and loads")


# -- MC_PACK_DISC: a physical disc's pack (MSG_ADDR holds its 16 IP bytes at 0x20) -----------
print("MC_PACK_DISC")
DID = b"T-77777   V1.000"             # the fixture on the card (mkfwdisc.py)
TRID = DID                           # the tests replace the fixture's contents
DIDA = b"T-66666   V1.000"           # packs these tests put next to an image


def dpack(did=TRID, word=16, seed=1, n=64, disc=True, magic=b"SRTR", size_delta=0, entr_addr=0x06004000,
          disc_len=4):
    """A version 1 disc pack: MTCH (id + arbitrary CRCs), ENTR, an n-byte BLOB, DISC with word."""
    mtch = did + struct.pack("<IIII", 0x11111111, 0x22222222, 1000, 4096)
    entr = struct.pack("<IHHI", 1000, 100, 0, entr_addr) + bytes(range(1, 13))
    blob = struct.pack("<II", 0x02800000, n) + pattern(n, seed)
    secs = [(b"MTCH", mtch), (b"ENTR", entr), (b"BLOB", blob)]
    if disc:
        secs.append((b"DISC", struct.pack("<I", word).ljust(disc_len, b"\0")))
    off = 12 + 12 * len(secs)
    out = magic + struct.pack("<HHI", 1, len(secs), off + sum(len(d) for _, d in secs) + size_delta)
    for tag, d in secs:
        out += tag + struct.pack("<II", off, len(d))
        off += len(d)
    return out + b"".join(d for _, d in secs), mtch, entr, blob[8:]


def dpack_bytes(*a, **k):
    return dpack(*a, **k)[0]


def disc_card(files, drop=()):
    """The base card minus the paths in drop, plus files; TR (the fixture's path) replaces its contents."""
    fat = Fat(bytearray(base))
    for p_ in drop:
        fat.delete(p_)
    for p_, d_ in dict(files).items():
        if p_ == TR:
            # The fixture keeps its directory entry: new contents in it.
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


def disc_call(files=(), did=TRID, list_first=False, drop=()):
    """Power on the base card plus files, put did at MSG_ADDR, MC_PACK_DISC: the reply."""
    power_on(disc_card(files, drop))
    ss(MC_HELLO)
    if list_first:
        ss(MC_LIST)
    m.uc.mem_write(0x610a0000, did)
    ok, v = ss(MC_PACK_DISC)
    run_for(50)
    return v if ok else None


def mode_word():
    return sdram(0x800000 + 16, 4)


TR = "SAROO/TRANS/T-77777_V1.000.lang"
fixture = Fat(bytearray(base)).get(TR)
check(fixture is not None, "the card has the T-77777 disc pack fixture (rebuild fw.img with mkfwdisc.py)")
pk, mt, en, bl = dpack(seed=5)

# Found in /SAROO/TRANS/ (the fixture, from mkfwdisc.py): reply 1, MTCH and ENTR at MSG_ADDR,
# BLOB in the pack area, the mode word big-endian 1 at the DISC offset, the rest untouched.
v = disc_call(did=DID)
sd0 = fixture or b"\0" * 100
check(v == 1, "disc pack in TRANS loads: reply %s" % v)
check(sdram(0xa0000, 32) == sd0[sd0.index(b"T-77777"):][:32], "MTCH (32 bytes) is at MSG_ADDR")
check(sdram(0xa0020, 24) == struct.pack("<IHHI", 1000, 100, 0, 0x06004000) + bytes(12), "ENTR (24 bytes) is at MSG_ADDR+32")
want = bytearray(pattern(64, 77))
want[16:20] = b"\0\0\0\1"
check(sdram(0x800000, 64) == bytes(want), "BLOB is in the pack area with the mode word 1 (big-endian) at BLOB+16, nothing else changed")
check(sdram(0x800000 + 64, 16) == bytes(16), "nothing written past the BLOB")

# After success no pack is active: a following normal mount runs its pack check with none active.
ss(MC_HELLO)
ss(MC_LIST)
ss(MC_MOUNT, 0)
n0 = m.console.count(b"menu: pack check")
ok, v = ss(MC_PACK)
run_for(50)
tail = bytes(m.console[m.console.rindex(b"menu: pack check"):]).split(b"\n")[0].strip()
check(m.console.count(b"menu: pack check") == n0 + 1 and tail.endswith(b"-1 sectors replaced"),
      "after a disc load a normal mount (Alpha, no pack) has no pack active: %s" % tail)
ok, v = ss(MC_BOOT, 0)
check(ok and v == 0, "MC_BOOT after a disc load")
run_for(50)
check(m.console.count(b"trans: loaded") == 1, "only the disc load logged a load (%d)" % m.console.count(b"trans: loaded"))

# Mode word offsets and 0xffffffff (no word); a different id and offset.
v = disc_call({TR: dpack_bytes(word=0xffffffff, seed=9)})
check(v == 1 and sdram(0x800000, 64) == pattern(64, 9), "0xffffffff: no mode word is written, BLOB exact (%s %s)" % (v, sdram(0x800000, 24).hex()))
v = disc_call({TR: dpack_bytes(word=0, seed=9)})
check(v == 1 and sdram(0x800000, 4) == b"\0\0\0\1" and sdram(0x800004, 60) == pattern(64, 9)[4:], "offset 0: word 1 big-endian at the start")
v = disc_call({TR: dpack_bytes(word=60, seed=9)})
check(v == 1 and sdram(0x800000 + 60, 4) == b"\0\0\0\1" and sdram(0x800000, 60) == pattern(64, 9)[:60], "offset blob_size-4: the last word")
v = disc_call({TR: dpack_bytes(word=61, seed=9)})
check(v == 0, "an offset past blob_size-4 is refused (%s)" % v)

# Found next to an image: with the list empty (no MC_LIST before), and after listing.
adj = {"SAROO/ISO/Zeta.lang": dpack_bytes(did=DIDA, seed=21)}
nolist = {"did": DIDA}
v = disc_call(adj, **nolist)
check(v == 1 and sdram(0x800000, 16) == pattern(64, 21)[:16] and sdram(0x800000 + 16, 4) == b"\0\0\0\1",
      "pack next to Zeta.iso found with an empty game list: BLOB seed 21 (reply %s)" % v)
check(sdram(0xa0000, 16) == DIDA, "adjacent: MTCH at MSG_ADDR")
v = disc_call(adj, list_first=True, **nolist)
check(v == 1 and sdram(0x800000, 16) == pattern(64, 21)[:16], "pack next to Zeta.iso found after the list was built (reply %s)" % v)
v = disc_call({"SAROO/ISO/Test Game/test.lang": dpack_bytes(did=DIDA, seed=22)}, **nolist)
check(v == 1 and sdram(0x800000, 16) == pattern(64, 22)[:16], "pack next to a cue in a folder (test.lang) found (reply %s)" % v)

# TRANS wins over an image's pack.
v = disc_call({"SAROO/ISO/Zeta.lang": dpack_bytes(seed=21), TR: dpack_bytes(seed=31)})
check(v == 1 and sdram(0x800000, 16) == pattern(64, 31)[:16], "/SAROO/TRANS/ is tried before the images' packs (%s %s)" % (v, sdram(0x800000, 16).hex()))
# A bad pack in TRANS falls through to the images.
v = disc_call({"SAROO/ISO/Zeta.lang": dpack_bytes(seed=21), TR: dpack_bytes(disc=False)})
check(v == 1 and sdram(0x800000, 16) == pattern(64, 21)[:16], "a refused TRANS pack falls through to the adjacent one (reply %s)" % v)

# None for an image skips its adjacent pack (Alpha.iso = none in the card's trans.txt).
a = {"SAROO/ISO/Alpha.lang": dpack_bytes(did=DIDA, seed=41)}
v = disc_call(a, **nolist)
check(v == 0, "Alpha's adjacent pack is skipped: its saved choice is none (%s)" % v)
v = disc_call(dict(a, **{"SAROO/trans.txt": b"# no choices\n"}), **nolist)
check(v == 1 and sdram(0x800000, 16) == pattern(64, 41)[:16], "the same pack loads once the none is gone (%s)" % v)
v = disc_call(dict(a, **{"SAROO/ISO/Zeta.lang": dpack_bytes(did=DIDA, seed=42)}), **nolist)
check(v == 1 and sdram(0x800000, 16) == pattern(64, 42)[:16], "none skips only Alpha: Zeta's adjacent pack is found (%s)" % v)

# Refusals: product, version, no DISC, corrupt, bad DISC length, bad ENTR. Always reply 0, nothing active.
v = disc_call({TR: dpack_bytes()})
check(v == 1, "(control) the same pack, unbroken, loads (%s)" % v)
refused = [
    ("product mismatch", dpack_bytes(did=b"T-77778   V1.000")),
    ("version mismatch", dpack_bytes(did=b"T-77777   V1.001")),
    ("a valid pack without a DISC section", dpack_bytes(disc=False)),
    ("a bad magic", dpack_bytes(magic=b"SRTX")),
    ("a wrong file size in the header", dpack_bytes(size_delta=1)),
    ("a DISC section of 8 bytes", dpack_bytes(disc_len=8)),
    ("an ENTR address outside high work RAM", dpack_bytes(entr_addr=0x06100000)),
    ("an ENTR address that is odd", dpack_bytes(entr_addr=0x06004001)),
]
for what, data in refused:
    v = disc_call({TR: data})
    check(v == 0 and sdram(0x800000, 64) != pattern(64, 1) and
          b"trans: loaded" not in m.console, "%s is refused (reply %s)" % (what, v))
v = disc_call({TR: dpack_bytes()}, did=b"T-77778   V1.000")
check(v == 0, "a T-77777 pack is not found for T-77778 (no file of that name) (%s)" % v)
v = disc_call({TR: dpack_bytes()}, did=b"T-77777   V1.001")
check(v == 0, "a pack for V1.000 is not found for V1.001 (%s)" % v)
p = dpack_bytes()
v = disc_call({TR: p[:40]})
check(v == 0, "a truncated pack is refused (%s)" % v)

# An image game's normal pack loading still works after a disc load (and a failed one).
power_on(disc_card({TR: dpack_bytes(seed=51), "SAROO/trans.txt": b"Alpha.iso = none\n"}))
ss(MC_HELLO)
m.uc.mem_write(0x610a0000, TRID)
ok, v = ss(MC_PACK_DISC)
check(ok and v == 1 and sdram(0x800000, 16)[:16] == pattern(64, 51)[:16], "disc load, then an image game (%s %s)" % (v, sdram(0x800000, 16).hex()))
m.uc.mem_write(0x610a0000, b"T-00000   V1.000")
ok, v = ss(MC_PACK_DISC)
check(ok and v == 0, "an unknown disc: reply 0")
n0 = m.console.count(b"trans: loaded")
ss(MC_HELLO)
ss(MC_LIST)
ok, v = ss(MC_MOUNT, 1)
check(ok and v & ~MOUNT_VERIFY == 0x3000 | MOUNT_PACK, "Test Game mounts with MOUNT_PACK after a disc load (%#x)" % v)
ok, v = ss(MC_PACK)
run_for(50)
tail = bytes(m.console[m.console.rindex(b"menu: pack check"):]).split(b"\n")[0].strip()
check(ok and m.console.count(b"trans: loaded") == n0 + 1 and blob() == pattern(32, 11) and not tail.endswith(b"-1 sectors replaced"),
      "its own pack loads normally after the disc loads: BLOB seed 11 (%s)" % tail)
ok, v = ss(MC_BOOT, 4)
check(ok and v == 0, "and boots")

# Physical-disc translation preference: defaults on, is independent of saves,
# and must gate MCU loading even if an older menu sends MC_PACK_DISC directly.
MC_DISC_PACKS = 0x0118
DISC_PACKS_OFF = "SAROO/discpack.off"
power_on(disc_card({TR: dpack_bytes(seed=61), "SAROO/trans.txt": b"Alpha.iso = none\n"}))
ss(MC_HELLO)
ok, v = ss(MC_DISC_PACKS, 2)
check(ok and v == 1, "physical-disc translations default to On")
ok, v = ss(MC_DISC_PACKS, 0)
check(ok and v == 0 and sd_file(DISC_PACKS_OFF) == b"",
      "turning physical-disc translations Off persists its marker")
m.uc.mem_write(0x61800000, b"\xa5" * 64)
m.uc.mem_write(0x610a0000, TRID)
n0 = m.console.count(b"trans: loaded")
ok, v = ss(MC_PACK_DISC)
check(ok and v == 0 and sdram(0x800000, 64) == b"\xa5" * 64 and
      m.console.count(b"trans: loaded") == n0,
      "translations Off refuses a matching pack without loading its BLOB")
ok, v = ss(MC_DISC_PACKS, 3)
ok2, v2 = ss(MC_DISC_PACKS, 2)
check(ok and v == -2 and ok2 and v2 == 0,
      "invalid translation preference leaves the setting unchanged")
power_on(bytes(m.sd))
ss(MC_HELLO)
ok, v = ss(MC_DISC_PACKS, 2)
check(ok and v == 0, "translation preference survives a power cycle")

# An image's translation remains available while physical-disc translations are Off.
ss(MC_LIST)
ss(MC_MOUNT, 1)
ok, v = ss(MC_PACK)
check(ok and blob() == pattern(32, 11),
      "physical-disc translation setting does not disable image translation packs")

# System-memory saves remain usable while physical-disc translations are disabled.
power_on(disc_card({TR: dpack_bytes(seed=61), DISC_PACKS_OFF: b"",
                    SD_SETTING: b"", SVF: sv_file([(TRID, mine)])}))
ss(MC_HELLO)
m.uc.mem_write(0x610a0000, TRID)
ok, v = ss(MC_PACK_DISC)
ss(MC_BOOT, 3)
m.uc.mem_write(0x610a0000, TRID)
ok2, v2 = ss(MC_DISC_SAVE)
check(ok and v == 0 and ok2 and v2 == 1 and sdram(0x200000, SLOT) == mine,
      "translations Off still prepares physical-disc SD system memory")
m.uc.mem_write(0x61200000, chg)
ok, v = ss(MC_SV_FLUSH)
check(ok and v == 0 and sd_file(SVF)[SLOT:2*SLOT] == chg,
      "physical-disc SD saves still flush with translations Off")
ss(MC_BOOT, 3)
m.uc.mem_write(0x610a0000, b" " * 16)
ok, v = ss(MC_DISC_SAVE)
ok2, v2 = ss(MC_SV_FLUSH)
check(ok and v == -3 and ok2 and v2 == -1,
      "a blank physical-disc product ID is refused and clears the old save mount")
ok, v = ss(MC_DISC_PACKS, 1)
check(ok and v == 1 and sd_file(DISC_PACKS_OFF) is None,
      "turning translations On removes the disabled marker")
power_on(bytes(m.sd))
ss(MC_HELLO)
ok, v = ss(MC_DISC_PACKS, 2)
m.uc.mem_write(0x610a0000, TRID)
ok2, v2 = ss(MC_PACK_DISC)
check(ok and v == 1 and ok2 and v2 == 1 and
      sdram(0x800000, 16) == pattern(64, 61)[:16],
      "re-enabled translations survive power-on and load the matching disc pack")

# Choosing SD system memory does not choose a backup cartridge or remove RAM mode.
v, h = sv_boot({SD_SETTING: b"", SVF: sv_file([(key, mine)])},
               cfg=cfg0.replace(sect, b"[T-22222]\nbackup = off\n"))
check(v >= 0 and v & MOUNT_CARTBOOT and v & 0x3000 == 0x3000 and not v & MOUNT_BACKUP and
      h & HELLO_SAVEMEM and h & 0x3000 == 0x3000 and not h & HELLO_BACKUP,
      "global SD system memory with backup Off preserves default 4 MB RAM mode")

print("\n%s (%d failures)" % ("PASS" if not fails else "FAIL", len(fails)))
if fails:
    print("\n".join("  - " + x for x in fails))
    tail = m.console.decode("latin-1")[-3000:]
    print("--- console tail ---\n" + tail)
sys.exit(1 if fails else 0)
