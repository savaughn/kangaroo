#!/usr/bin/env python3
"""Compare cdt_real.bin and cdt_saroo.bin from the CD-block timing test.

Usage: analyze.py SD_ROOT_OR_DIR [--timeline TAG]

Prints per-scenario metrics side by side. --timeline dumps every event for
one scenario (by number or name) from both logs.
"""
import struct
import sys
from pathlib import Path
from statistics import median

HDR = struct.Struct(">4s11I64s408s")
EVT = struct.Struct(">IBBH4H")

EV_REG, EV_CMD, EV_RSP, EV_MARK, EV_CLR, EV_DRAIN, EV_TIMEOUT = range(1, 8)
EV_NAMES = {1: "reg", 2: "cmd", 3: "rsp", 4: "mark", 5: "clr", 6: "drain", 7: "TIMEOUT"}

TAGS = ["", "init", "auth", "toc", "latency", "idle", "seek1", "seek2",
        "seek3", "seek4", "stream", "buffull", "cdda"]

STATUS = {0: "BUSY", 1: "PAUSE", 2: "STANDBY", 3: "PLAY", 4: "SEEK", 5: "SCAN",
          6: "OPEN", 7: "NODISC", 8: "RETRY", 9: "ERROR", 10: "FATAL"}

HIRQ_CSCT, HIRQ_BFUL, HIRQ_PEND = 0x0004, 0x0008, 0x0010


class Log:
    def __init__(self, path):
        raw = path.read_bytes()
        f = HDR.unpack_from(raw, 0)
        if f[0] != b"CDT1":
            raise SystemExit(f"{path}: bad magic {f[0]!r}")
        (_, self.version, self.backend, n, frt, ss_us, vblanks, tvstat,
         self.ss_ver, self.flags, self.auth_rc, self.auth_status, disc, self.toc) = f
        self.disc = disc.split(b"\0")[0].decode("latin-1")
        pal = tvstat & 1
        vb_us = 2400000 if pal else 2002002
        # VBlank is the reference: SAROO's FPGA "1 MHz" counter was measured
        # running ~2% slow, while the FRT agrees with the nominal 26.87 MHz
        # clock and VBlank to ~0.3%.
        self.hz = frt * 1e6 / vb_us
        drift = (ss_us - vb_us) * 100.0 / vb_us if ss_us else 0
        self.clock_note = f"FRT {self.hz/1e3:.1f} kHz from VBlank; FPGA timer {drift:+.1f}%"
        self.events = [EVT.unpack_from(raw, 1024 + i * 16) for i in range(n)]

    def ms(self, ticks):
        return ticks * 1000.0 / self.hz

    def scenario(self, tag):
        return [e for e in self.events if e[2] == tag]


def status_of(e):
    return (e[4] >> 8) & 0x0F


def fad_of(e):
    return ((e[6] & 0xFF) << 16) | e[7]


def rising(evs, bit):
    """Times at which HIRQ `bit` went from clear to set."""
    out, prev = [], 0
    for e in evs:
        if e[1] in (EV_REG, EV_RSP, EV_CMD, EV_CLR):
            cur = e[3] & bit
            if cur and not prev:
                out.append(e[0])
            prev = cur
    return out


def status_track(log, evs):
    """Compressed list of (ms from scenario start, status name)."""
    if not evs:
        return []
    t0, out, last = evs[0][0], [], None
    for e in evs:
        if e[1] in (EV_REG, EV_RSP):
            s = status_of(e)
            if s != last:
                out.append((log.ms(e[0] - t0), STATUS.get(s, hex(s))))
                last = s
    return out


def metrics(log):
    m = {}
    ev = log.scenario(TAGS.index("latency"))
    lat = [log.ms(r[0] - c[0]) * 1000 for c, r in zip(ev, ev[1:])
           if c[1] == EV_CMD and r[1] == EV_RSP]
    if lat:
        m["get status latency us (median / max)"] = f"{median(lat):.0f} / {max(lat):.0f}"

    ev = [e for e in log.scenario(TAGS.index("idle")) if e[1] == EV_REG]
    if len(ev) > 2:
        gaps = [log.ms(b[0] - a[0]) for a, b in zip(ev, ev[1:])]
        m["idle report interval ms (median)"] = f"{median(gaps):.2f}"
    else:
        m["idle report interval ms (median)"] = f"{len(ev)} updates"

    for i in range(1, 5):
        tag = TAGS.index(f"seek{i}")
        ev = log.scenario(tag)
        track = status_track(log, ev)
        cmd = next((e for e in ev if e[1] == EV_CMD), None)
        target = (((cmd[4] & 0x7F) << 16) | cmd[5]) if cmd else 0
        m[f"seek{i} to {target}"] = " > ".join(f"{s}@{t:.0f}" for t, s in track) or "-"

    ev = log.scenario(TAGS.index("stream"))
    csct = rising(ev, HIRQ_CSCT)
    drains = [e for e in ev if e[1] == EV_DRAIN]
    if ev and drains:
        play = next((e for e in ev if e[1] == EV_CMD and (e[4] >> 8) == 0x10), ev[0])
        m["stream first sector ms"] = f"{log.ms(drains[0][0] - play[0]):.1f}"
        span = log.ms(drains[-1][0] - drains[0][0])
        if span > 0:
            m["stream sectors/s"] = f"{(len(drains) - 1) * 1000 / span:.1f}"
    if len(csct) > 2:
        gaps = sorted(log.ms(b - a) for a, b in zip(csct, csct[1:]))
        m["CSCT interval ms (median / p95 / max)"] = (
            f"{median(gaps):.2f} / {gaps[int(len(gaps) * 0.95)]:.2f} / {gaps[-1]:.2f}")

    ev = log.scenario(TAGS.index("buffull"))
    b = rising(ev, HIRQ_BFUL)
    if ev:
        m["buffer full at ms"] = f"{log.ms(b[0] - ev[0][0]):.0f}" if b else "never"

    ev = log.scenario(TAGS.index("cdda"))
    if ev:
        pend = rising(ev, HIRQ_PEND)
        m["cdda PEND ms"] = f"{log.ms(pend[0] - ev[0][0]):.0f}" if pend else "none"
        plays = [e for e in ev if e[1] == EV_REG and status_of(e) == 3]
        if len(plays) > 2:
            span = log.ms(plays[-1][0] - plays[0][0])
            if span > 0:
                m["cdda FAD rate sectors/s"] = (
                    f"{(fad_of(plays[-1]) - fad_of(plays[0])) * 1000 / span:.1f}")
    timeouts = sum(1 for e in log.events if e[1] == EV_TIMEOUT)
    m["timeouts"] = str(timeouts)
    return m


def timeline(log, tag):
    ev = log.scenario(tag)
    if not ev:
        print("  (no events)")
        return
    t0 = ev[0][0]
    for e in ev:
        t, typ, _, hirq, c1, c2, c3, c4 = e
        print(f"  {log.ms(t - t0):9.3f} ms  {EV_NAMES.get(typ, typ):7s} "
              f"hirq={hirq:04x} cr={c1:04x} {c2:04x} {c3:04x} {c4:04x}  "
              f"{STATUS.get(status_of(e), '') if typ in (EV_REG, EV_RSP) else ''}")


def main():
    args = sys.argv[1:]
    if not args:
        raise SystemExit(__doc__)
    root = Path(args[0])
    if (root / "SAROO").is_dir():
        root = root / "SAROO"
    logs = {}
    for name in ("real", "saroo"):
        p = root / f"cdt_{name}.bin"
        if p.exists():
            logs[name] = Log(p)
    if not logs:
        raise SystemExit(f"no cdt_*.bin in {root}")

    for name, lg in logs.items():
        extra = " (no image matched the key: different disc!)" if lg.flags & 1 else ""
        print(f"{name}: {len(lg.events)} events, disc '{lg.disc}'{extra}, "
              f"auth rc {lg.auth_rc:#x} status {lg.auth_status}; {lg.clock_note}")
    if len(logs) == 2:
        a, b = logs["real"].toc, logs["saroo"].toc
        if a == b:
            print("TOC: identical")
        else:
            diffs = [i // 4 for i in range(0, 408, 4) if a[i:i + 4] != b[i:i + 4]]
            print(f"TOC: DIFFERS at entries {diffs} (different disc or revision?)")
    print()

    if "--timeline" in args:
        sel = args[args.index("--timeline") + 1]
        tag = int(sel) if sel.isdigit() else TAGS.index(sel)
        for name, lg in logs.items():
            print(f"== {name}: {TAGS[tag]} ==")
            timeline(lg, tag)
        return

    ms = {name: metrics(lg) for name, lg in logs.items()}
    keys = list(dict.fromkeys(k for m in ms.values() for k in m))
    w = max(len(k) for k in keys)
    print(f"{'':{w}}  " + "  ".join(f"{n:<28}" for n in logs))
    for k in keys:
        print(f"{k:{w}}  " + "  ".join(f"{ms[n].get(k, '-'):<28}" for n in logs))


if __name__ == "__main__":
    main()
