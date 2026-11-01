#!/usr/bin/env python3
"""Drive a SAROO mcuapp.bin through a game-load sequence as the Saturn would.

Boots on disc.img, sets SAROO_EN, loads disc 0 over the SS command channel,
then issues CD-block commands and reads sector data from the FIFO. Prints one
line per command (response, HIRQ, latency) and checks the sector contents.
Usage: cdtest.py MCUAPP.bin [SD.img]
"""
import struct
import sys

from stm32h7 import Machine

CMOK, DRDY, CSCT, PEND, ESEL, EHST = 0x1, 0x2, 0x4, 0x10, 0x40, 0x80
STATUS = {0: "BUSY", 1: "PAUSE", 2: "STANDBY", 3: "PLAY", 4: "SEEK", 6: "OPEN",
          7: "NODISC", 9: "ERROR", 0xFF: "REJECT"}

m = Machine(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else "disc.img",
            trace=None, log=lambda *a: None)
f = m.fpga
fails = []


def check(cond, what):
    if not cond:
        fails.append(what)
        print("  FAIL:", what)


def run_until(cond, ms):
    end = m.us() + ms * 1000
    return m.run(until_us=end, until=lambda _m: cond()) == "condition"


def ss(cmd, arg=0, ms=3000):
    f.saturn_ss_cmd(cmd, arg)
    ok = run_until(lambda: f.ss_cmd == 0, ms)
    return ok, f.ss_arg


def cdc(name, cr, ms=500, quiet=False):
    f.hirq &= ~CMOK
    t0 = m.us()
    f.saturn_command(cr)
    ok = run_until(lambda: f.hirq & CMOK, ms)
    dt = (m.us() - t0) / 1000
    r = list(f.resp)
    st = r[0] >> 8
    if not quiet:
        print("  %-18s cr=%s -> %s %-7s hirq=%04x %6.2f ms" % (
            name, " ".join("%04x" % c for c in cr), " ".join("%04x" % x for x in r),
            STATUS.get(st & 0x0F if st != 0xFF else st, "%02x" % st), f.hirq, dt))
    check(ok, name + " got CMOK")
    return r


def status():
    return cdc("get_status", [0, 0, 0, 0], quiet=True)[0] >> 8 & 0x0F


def read_fifo(nwords, ms=200):
    out = []
    end = m.us() + ms * 1000
    while len(out) < nwords and m.us() < end:
        if f.fifo:
            out += f.saturn_read_fifo(nwords - len(out))
        else:
            run_until(lambda: bool(f.fifo), 5)
    return out


def words_to_bytes(w):
    return b"".join(struct.pack("<H", x) for x in w)


# -- boot -----------------------------------------------------------------
check(run_until(lambda: b"stm32>" in m.console, 3000), "boot to shell")
print("boot: %.1f ms" % (m.us() / 1000))
f.r[0x14] = 0x8000                      # SAROO_EN, as Firm_Saturn sets it

ok, n = ss(0x0002, 0)
print("LISTDISC ->", ok, n, m.console.decode("latin-1").rsplit("Total discs", 1)[-1].split("\n")[0])
ok, rv = ss(0x0003, 0)
print("LOADDISC ->", ok, rv)
check(ok and rv == 0, "load disc 0")

# -- CD block ---------------------------------------------------------------
print("commands:")
cdc("get_status", [0x0000, 0, 0, 0])
cdc("get_hw_info", [0x0100, 0, 0, 0])
cdc("init_cdblock", [0x0400, 0x0001, 0, 0x040F])
r = cdc("get_toc_info", [0x0200, 0, 0, 0])
toc = read_fifo(102 * 2)
cdc("end_trans", [0x0600, 0, 0, 0])
check(len(toc) == 204, "TOC is 408 bytes")
tb = words_to_bytes(toc)
t1, t2 = struct.unpack(">I", tb[0:4])[0], struct.unpack(">I", tb[4:8])[0]
print("  TOC t1=%08x t2=%08x first=%08x last=%08x leadout=%08x" % (
    t1, t2, *struct.unpack(">3I", tb[396:408])))
check(t1 == 0x41000096, "track 1 data at FAD 150")
check(t2 == 0x01000384, "track 2 audio at FAD 900")
cdc("get_session_info", [0x0300, 0, 0, 0])
cdc("set_sector_length", [0x6000, 0x0000, 0, 0])
cdc("reset_selector", [0x4800, 0, 0, 0])
cdc("set_cdev_connect", [0x3000, 0, 0x0000, 0])

# Play 16 sectors from FAD 166 and wait until the buffer has them.
start, count = 166, 16
cdc("play_cd", [0x1080, start, 0x0080, count])
t0 = m.us()
run_until(lambda: (cdc("get_sector_num", [0x5100, 0, 0, 0], quiet=True)[3] >= count)
          or False, 2000)
nsec = f.resp[3]
dt = (m.us() - t0) / 1000
print("  %d sectors buffered after %.2f ms (%.0f sectors/s)" % (nsec, dt, nsec / dt * 1000 if dt else 0))
check(nsec == count, "16 sectors buffered")
run_until(lambda: f.hirq & PEND, 500)
check(f.hirq & PEND, "PEND after play range")
print("  status after play: %s" % STATUS.get(status()))

cdc("get_sector_data", [0x6100, 0, 0x0000, count])
data = words_to_bytes(read_fifo(1024 * count))
cdc("end_trans", [0x0600, 0, 0, 0])
bad = []
for i in range(count):
    sec = data[i * 2048:(i + 1) * 2048]
    want = struct.pack(">I", start + i) + bytes((start + i + j) & 0xFF for j in range(4, 2048))
    if sec != want:
        bad.append(start + i)
print("  read %d bytes, %d/%d sectors match" % (len(data), count - len(bad), count))
check(not bad and len(data) == 2048 * count, "sector data matches disc")
cdc("get_sector_num", [0x5100, 0, 0, 0])

# Seek elsewhere and time it.
t0 = m.us()
cdc("seek_cd", [0x1180, 400, 0, 0])
run_until(lambda: status() == 1, 1000)
print("  seek to PAUSE: %.2f ms" % ((m.us() - t0) / 1000))

# Start CDDA on track 2 and look at the subcode position.
cdc("play_cd", [0x1000, 0x0201, 0x0000, 0x0299])
run_until(lambda: status() == 3, 1000)
run_until(lambda: False, 200)
r = cdc("get_cd_status", [0x0000, 0, 0, 0])
fad = (r[2] & 0xFF) << 16 | r[3]
print("  CDDA: status %s track %d fad %d" % (STATUS.get(r[0] >> 8 & 0xF), r[1] & 0xFF, fad))
check(r[0] >> 8 & 0xF == 3, "CDDA playing")
check(900 <= fad < 1200, "CDDA FAD in track 2")

print("\n".join(l for l in m.console.decode("latin-1").splitlines() if "!" in l or "err" in l.lower())[-600:])
print("RESULT:", "PASS" if not fails else "FAIL %s" % fails)
