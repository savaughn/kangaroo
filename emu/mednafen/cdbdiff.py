#!/usr/bin/env python3
"""Compare two CD-block command logs and report where they first diverge.

    cdbdiff.py A.log B.log [--time-ms 50] [--context 6] [--no-polls] [--summary]

Reads the firmware's log format (cdb_log_save in firmware/mcu/cdb.c), which
is what both emulator backends write (emu/mednafen) and what the cart leaves
in /SAROO/fw_bootlog.txt:

    n  time_s  CR1 CR2 CR3 CR4 > RESP1-4  raised  HIRQ-before  xREPEATS

Get-status polls (command 00) are folded into one entry per run, with the
last response. Events (CR1 = ffxx, firmware only) are skipped.

Runs of the same command with the same arguments (polling loops such as
GetSecNum) are folded the same way, keeping the last response, unless
--no-fold is given. The commands are then aligned on (command, arguments) with difflib, so one side
issuing an extra command doesn't throw off the rest. Then three things are
checked, and the first instance of each is shown with context:

  sequence  a command on one side has no counterpart on the other
  status    aligned commands answered with a different status byte
            (RESP1 >> 8, the periodic-report bit 0x20 ignored)
  response  same status but different response words (polls excluded: their
            position words depend on timing)
  timing    the time since the previous aligned command differs by more than
            --time-ms
"""
import argparse
import difflib
import re
import sys
from collections import Counter, defaultdict

CMD_RE = re.compile(r'^\s*(\d+)\s+(\d+)\.(\d+)\s+((?:[0-9a-f]{4}\s){4})>\s+((?:[0-9a-f]{4}\s+){4})([0-9a-f]{4})\s+([0-9a-f]{4})\s+x(\d+)')
OPEN_RE = re.compile(r'^\s*(\d+)\s+(\d+)\.(\d+)\s+((?:[0-9a-f]{4}\s){4})>\s+\.\.\.')
EVT_RE = re.compile(r'^\s*(\d+)\s+(\d+)\.(\d+)\s+event')

NAMES = {
    0x00: 'GetStatus', 0x01: 'GetHwInfo', 0x02: 'GetToc', 0x03: 'GetSession',
    0x04: 'Init', 0x05: 'Open', 0x06: 'EndTrans', 0x10: 'Play', 0x11: 'Seek',
    0x12: 'Scan', 0x20: 'GetSubcode', 0x30: 'SetCdDev', 0x31: 'GetCdDev',
    0x32: 'GetLastBuf', 0x40: 'SetFltRange', 0x41: 'GetFltRange',
    0x42: 'SetFltSubh', 0x43: 'GetFltSubh', 0x44: 'SetFltMode',
    0x45: 'GetFltMode', 0x46: 'SetFltConn', 0x47: 'GetFltConn', 0x48: 'ResetSel',
    0x50: 'GetBufSize', 0x51: 'GetSecNum', 0x52: 'CalcActSize',
    0x53: 'GetActSize', 0x54: 'GetSecInfo', 0x55: 'FadSearch',
    0x56: 'GetFadSearch', 0x60: 'SetSecLen', 0x61: 'GetSecData',
    0x62: 'DelSecData', 0x63: 'GetDelSecData', 0x64: 'PutSecData',
    0x65: 'CopySecData', 0x66: 'MoveSecData', 0x67: 'GetCopyErr',
    0x70: 'ChangeDir', 0x71: 'ReadDir', 0x72: 'GetFileScope',
    0x73: 'GetFileInfo', 0x74: 'ReadFile', 0x75: 'AbortFile',
    0xe0: 'AuthDevice', 0xe1: 'GetAuthStatus', 0xe2: 'GetMpegRom',
}

STATUS = {0x00: 'BUSY', 0x01: 'PAUSE', 0x02: 'STANDBY', 0x03: 'PLAY',
          0x04: 'SEEK', 0x05: 'SCAN', 0x06: 'OPEN', 0x07: 'NODISC',
          0x08: 'RETRY', 0x09: 'ERROR', 0x0a: 'FATAL', 0xff: 'REJECT'}


class Entry:
    __slots__ = ('n', 'ms', 'cr', 'resp', 'raised', 'hirq', 'rep', 'done', 'line')

    @property
    def cmd(self):
        return self.cr[0] >> 8

    @property
    def key(self):
        if self.cmd == 0:
            return (0,)
        return tuple(self.cr)

    @property
    def status(self):
        if not self.done:
            return None
        s = self.resp[0] >> 8
        return s if s == 0xff else s & ~0x20

    def describe(self):
        name = NAMES.get(self.cmd, 'cmd%02x' % self.cmd)
        cr = ' '.join('%04x' % v for v in self.cr)
        if not self.done:
            r = '... never finished'
        else:
            r = ' '.join('%04x' % v for v in self.resp)
            st = self.resp[0] >> 8
            r += '  %-6s' % status_name(st)
            r += ' raised %04x' % self.raised
        rep = ' x%d' % self.rep if self.rep > 1 else ''
        return '%5d %8.3f  %-12s %s > %s%s' % (self.n, self.ms / 1000, name, cr, r, rep)


def status_name(st):
    if st == 0xff:
        return 'REJECT'
    s = STATUS.get(st & 0x0f, '%02x' % st)
    if st & 0x80:
        s += '+WAIT'
    if st & 0x40:
        s += '+DTREQ'
    return s


def parse(path, polls=True):
    out = []
    with open(path, 'r', errors='replace') as f:
        for line in f:
            line = line.rstrip('\r\n')
            if not line or line.startswith('#') or EVT_RE.match(line):
                continue
            m = CMD_RE.match(line)
            e = Entry()
            if m:
                e.done = True
                e.resp = [int(x, 16) for x in m.group(5).split()]
                e.raised = int(m.group(6), 16)
                e.hirq = int(m.group(7), 16)
                e.rep = int(m.group(8))
            else:
                m = OPEN_RE.match(line)
                if not m:
                    continue
                e.done = False
                e.resp = [0, 0, 0, 0]
                e.raised = 0
                e.hirq = 0
                e.rep = 1
            e.n = int(m.group(1))
            e.ms = int(m.group(2)) * 1000 + int(m.group(3))
            e.cr = [int(x, 16) for x in m.group(4).split()]
            e.line = line
            if e.cr[0] >> 8 == 0xff:
                continue
            if not polls and e.cmd == 0:
                continue
            out.append(e)
    return out


def fold(log):
    out = []
    for e in log:
        if out and out[-1].done and out[-1].key == e.key:
            e.rep += out[-1].rep
            e.ms = out[-1].ms
            out[-1] = e
        else:
            out.append(e)
    return out


def show(a, b, ia, ib, ctx, title):
    print('== %s' % title)
    for side, log, i in (('A', a, ia), ('B', b, ib)):
        lo, hi = max(0, i - ctx), min(len(log), i + ctx + 1)
        print('  %s:' % side)
        for k in range(lo, hi):
            mark = '>>' if k == i else '  '
            print('   %s %s' % (mark, log[k].describe()))
    print()


def summary(name, log):
    cnt = Counter()
    t = defaultdict(int)
    for e in log:
        cnt[e.cmd] += e.rep
    print('%s: %d entries, %.3f s' % (name, len(log), (log[-1].ms / 1000) if log else 0))
    for c in sorted(cnt):
        print('   %02x %-14s %6d' % (c, NAMES.get(c, '?'), cnt[c]))


def main():
    ap = argparse.ArgumentParser(description='Diff two CD-block command logs.')
    ap.add_argument('a')
    ap.add_argument('b')
    ap.add_argument('--time-ms', type=float, default=50, help='timing threshold (default 50)')
    ap.add_argument('--context', type=int, default=6)
    ap.add_argument('--no-polls', action='store_true', help='leave get-status polls out entirely')
    ap.add_argument('--summary', action='store_true', help='also print per-command counts')
    ap.add_argument('--no-fold', action='store_true', help="don't fold runs of the same command")
    ap.add_argument('--all', action='store_true', help='list every divergence, not just the first of each kind')
    args = ap.parse_args()

    a = parse(args.a, polls=not args.no_polls)
    b = parse(args.b, polls=not args.no_polls)
    if not args.no_fold:
        a, b = fold(a), fold(b)
    print('A = %s  (%d entries)' % (args.a, len(a)))
    print('B = %s  (%d entries)' % (args.b, len(b)))
    print()
    if args.summary:
        summary('A', a)
        summary('B', b)
        print()

    sm = difflib.SequenceMatcher(None, [e.key for e in a], [e.key for e in b], autojunk=False)
    pairs = []
    first_seq = None
    for tag, i1, i2, j1, j2 in sm.get_opcodes():
        if tag == 'equal':
            pairs.extend(zip(range(i1, i2), range(j1, j2)))
        elif first_seq is None:
            first_seq = (i1, j1, tag, i2 - i1, j2 - j1)

    found = {}
    prev = None
    for ia, ib in pairs:
        ea, eb = a[ia], b[ib]
        if 'status' not in found or args.all:
            if ea.status != eb.status:
                found.setdefault('status', []).append((ia, ib))
        if ('response' not in found or args.all) and ea.cmd != 0 and ea.done and eb.done:
            if ea.status == eb.status and ea.resp != eb.resp:
                found.setdefault('response', []).append((ia, ib))
        if prev is not None and ('timing' not in found or args.all):
            da = ea.ms - a[prev[0]].ms
            db = eb.ms - b[prev[1]].ms
            if abs(da - db) > args.time_ms:
                found.setdefault('timing', []).append((ia, ib, da, db))
        prev = (ia, ib)

    ratio = sm.ratio()
    print('aligned %d of %d / %d entries (similarity %.3f)' % (len(pairs), len(a), len(b), ratio))
    print()

    first = []
    if first_seq:
        i1, j1, tag, na, nb = first_seq
        first.append((a[i1].ms if i1 < len(a) else 1e12, 'sequence'))
        show(a, b, min(i1, len(a) - 1), min(j1, len(b) - 1), args.context,
             'sequence: first %s (A %d entries vs B %d entries) at A#%d / B#%d'
             % (tag, na, nb, i1, j1))
    else:
        print('== sequence: identical command sequence\n')

    for kind in ('status', 'response', 'timing'):
        items = found.get(kind)
        if not items:
            print('== %s: no difference\n' % kind)
            continue
        for it in (items if args.all else items[:1]):
            ia, ib = it[0], it[1]
            first.append((a[ia].ms, kind))
            if kind == 'status':
                t = 'status: %s vs %s' % (status_name(a[ia].resp[0] >> 8) if a[ia].done else '...',
                                          status_name(b[ib].resp[0] >> 8) if b[ib].done else '...')
            elif kind == 'response':
                t = 'response words differ'
            else:
                t = 'timing: %d ms vs %d ms since the previous aligned command' % (it[2], it[3])
            show(a, b, ia, ib, args.context, '%s at A#%d (%.3f s) / B#%d (%.3f s)'
                 % (t, a[ia].n, a[ia].ms / 1000, b[ib].n, b[ib].ms / 1000))

    if first:
        first.sort()
        print('first divergence: %s at %.3f s (A time)' % (first[0][1], first[0][0] / 1000))
        return 1
    print('no divergence')
    return 0


if __name__ == '__main__':
    sys.exit(main())
