#!/usr/bin/env python3
"""Run a list of games on both CD blocks and judge whether ours gets as far.

    batch.py sample50.txt [--out runs/sample50] [--seconds 90] [--only NAME]

For each Redump zip named in the list (one per line, '#' comments, extra
ssrun options after ' :: ', every=S for denser screenshots, press+S to
move the Start presses): unzip it
into ~/saturn-scratch unless it is already there, run ssrun with Mednafen's
CD block ("stock") and with our firmware ("saroo") side by side with the
same Start presses, then compare the screenshots. A copy this script
unzipped is deleted afterwards (the Mac has little free space); the library
is only read.

Progress is judged from screenshots, not the command logs, because the two
CD blocks are allowed to differ in timing. Every stock screenshot gets an
index; each saroo screenshot is matched to the nearest stock one by image
hash. The verdict:

  pass    saroo reached a screen stock showed in the last third of its run
          (or both ended on the same screen)
  live    saroo showed stock's furthest recognisable screen at the same
          moment, showed an identical frame (same CRC in frames.txt) at
          that point or later, then both moved into gameplay that plays out
          differently (no hash matches) while saroo's picture kept changing
  behind  saroo got stuck on an earlier stock screen
  differ  saroo's late screens match nothing stock showed

Writes OUT/<game>/{stock,saroo}/ (screenshots, frames.txt, the first 20,000
lines of cdb.log), OUT/<game>/diff.txt (the first divergence in the first
3,000 log entries) and OUT/summary.md.
"""
import argparse
import json
import re
import shutil
import subprocess
import sys
import zipfile
import os
from pathlib import Path

from PIL import Image, ImageStat

HERE = Path(__file__).resolve().parent
LIBRARY = Path(os.environ.get('SATURN_IMAGE_LIBRARY') or Path.home() / 'saturn-images')
SCRATCH = Path.home() / 'saturn-scratch'
PRESSES = ['20:start', '35:start', '50:start', '65:start', '80:start']
# Our firmware authenticates the disc in 4.45 s, as the real drive does
# (tests/cdtiming run2); Mednafen reads a few sectors and is done in about
# 0.13 s. Everything after the BIOS's auth runs 4.33 s later on ours in
# every game, so ours gets its Start presses and its run length shifted by
# that much, or a press lands at a different point in the game; its
# screenshots too, so both sides are captured at the same game moments.
AUTH_SHIFT = {'stock': 0.0, 'saroo': 4.33}


def dhash(path):
    with Image.open(path) as im:
        g = im.convert('L').resize((17, 16), Image.Resampling.LANCZOS)
    px = list(g.getdata())
    return sum((px[y*17+x] > px[y*17+x+1]) << (y*16+x) for y in range(16) for x in range(16))


def brightness(path):
    with Image.open(path) as im:
        return max(ImageStat.Stat(im.convert('RGB').resize((32, 32))).mean)


def shots(folder):
    out = []
    for p in sorted(folder.glob('shot_*.png')):
        t = float(re.search(r'shot_([\d.]+)\.png', p.name).group(1))
        dark = brightness(p) < 10
        out.append((t, p, None if dark else dhash(p)))
    return out


def near(a, b):
    return a is not None and b is not None and bin(a ^ b).count('1') <= 40


def judge(stock, saroo, frozen_saroo=0, reach=-1):
    """Return (verdict, detail)."""
    if not stock or not saroo:
        return 'error', 'no screenshots'
    n = len(stock)
    late = n - n // 3
    best = -1
    for _, _, h in saroo:
        for i, (_, _, sh) in enumerate(stock):
            if near(h, sh):
                best = max(best, i)
    last_same = near(stock[-1][2], saroo[-1][2]) or (stock[-1][2] is None and saroo[-1][2] is None)
    if best >= late or last_same:
        return 'pass', f'reached stock screen {best+1}/{n}'
    if best < 0:
        return 'differ', 'no saroo screen matches stock'
    on_time = any(near(h, stock[best][2]) and abs(j - best) <= 1 for j, (_, _, h) in enumerate(saroo))
    if on_time and reach >= stock[best][0] - 3 and frozen_saroo < 10 and best >= n // 2:
        return 'live', (f'matched stock screen {best+1}/{n} on time, same frame CRC at '
                        f'{reach:.0f}s, then gameplay differs')
    return 'behind', f'furthest stock screen {best+1}/{n} at t={stock[best][0]:.0f}s'


def crc_times(folder, shift):
    """First time each picture CRC appears in frames.txt, minus shift."""
    out = {}
    for l in (folder / 'frames.txt').read_text().splitlines():
        f = l.split()
        if l.startswith('#') or len(f) < 4:
            continue
        out.setdefault(f[3], float(f[0]) - shift)
    return out


def crc_reach(stock_dir, saroo_dir):
    """Latest stock time whose exact picture ours also showed within 3 s of
    the same (auth-aligned) moment."""
    st = crc_times(stock_dir, AUTH_SHIFT['stock'])
    sa = crc_times(saroo_dir, AUTH_SHIFT['saroo'])
    return max((t for c, t in st.items() if c in sa and abs(sa[c] - t) <= 3), default=-1)


def frozen_tail(folder):
    """Seconds at the end of the run where the picture did not change."""
    lines = [l for l in (folder / 'frames.txt').read_text().splitlines() if not l.startswith('#')]
    n = 0
    for l in reversed(lines):
        if l.rstrip().endswith('same'):
            n += 1
        else:
            break
    return n


def unzip(stem):
    target = SCRATCH / stem
    if target.exists() and list(target.glob('*.cue')):
        return target, False
    target.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(LIBRARY / f'{stem}.zip') as z:
        z.extractall(target)
    return target, True


def trim(log, keep=20000):
    if not log.exists():
        return
    with log.open() as f:
        head = [next(f, '') for _ in range(keep)]
    log.write_text(''.join(head))


def run_game(entry, args):
    stem, _, extra = entry.partition(' :: ')
    extra = extra.split()
    # 'every=S' takes screenshots every S seconds instead of 3, for a game
    # whose moving 3D needs denser samples to match a short lag.
    every = next((x[6:] for x in extra if x.startswith('every=')), '3')
    extra = [x for x in extra if not x.startswith('every=')]
    # 'press+S' moves every Start press S seconds later on both sides, for a
    # game where a press lands in the moment the two timings split.
    poff = sum(float(x[6:]) for x in extra if x.startswith('press+'))
    extra = [x for x in extra if not x.startswith('press+')]
    safe = re.sub(r'[^A-Za-z0-9]+', '_', stem).strip('_')
    out = args.out / safe
    if out.exists():
        shutil.rmtree(out)
    folder, made = unzip(stem)
    cue = sorted(folder.glob('*.cue'))[0]
    procs = {}
    for be in ('stock', 'saroo'):
        shift = AUTH_SHIFT[be]
        cmd = [str(HERE / 'ssrun'), '--backend', be, '--cue', str(cue), '--out', str(out / be),
               '--seconds', f'{args.seconds + shift:g}', '--shot-every', every,
               '--shot-from', f'{shift:g}'] + extra
        for p in PRESSES:
            t, _, button = p.partition(':')
            if int(t) < args.seconds:
                cmd += ['--press', f'{int(t) + poff + shift:g}:{button}']
        (out / be).mkdir(parents=True, exist_ok=True)
        procs[be] = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    for be, p in procs.items():
        text, _ = p.communicate()
        (out / be / 'stderr.txt').write_text(text)
    if made:
        shutil.rmtree(folder)
    st, sa = shots(out / 'stock'), shots(out / 'saroo')
    verdict, detail = judge(st, sa, frozen_tail(out / 'saroo'), crc_reach(out / 'stock', out / 'saroo'))
    for be in ('stock', 'saroo'):
        trim(out / be / 'cdb.log', 3000 if args.short_logs else 20000)
    diff = subprocess.run([sys.executable, str(HERE / 'cdbdiff.py'), str(out / 'stock/cdb.log'),
                           str(out / 'saroo/cdb.log')], capture_output=True, text=True, timeout=300)
    (out / 'diff.txt').write_text(diff.stdout + diff.stderr)
    first = next((l for l in diff.stdout.splitlines() if l.startswith(('== sequence', '== status', '== response'))), '')
    subprocess.run([sys.executable, str(HERE / 'contact.py'), str(out / 'shots.png'),
                    str(out / 'stock'), str(out / 'saroo')], capture_output=True)
    return {'game': entry, 'dir': safe, 'verdict': verdict, 'detail': detail,
            'frozen_stock': frozen_tail(out / 'stock'), 'frozen_saroo': frozen_tail(out / 'saroo'),
            'first_diff': first}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('list', type=Path)
    ap.add_argument('--out', type=Path, default=HERE / 'runs/sample50')
    ap.add_argument('--seconds', type=int, default=90)
    ap.add_argument('--only', action='append', default=[])
    ap.add_argument('--short-logs', action='store_true')
    args = ap.parse_args()
    games = [l.strip() for l in args.list.read_text().splitlines() if l.strip() and not l.startswith('#')]
    if args.only:
        games = [g for g in games if any(o.lower() in g.lower() for o in args.only)]
    args.out.mkdir(parents=True, exist_ok=True)
    resfile = args.out / 'results.json'
    results = json.loads(resfile.read_text()) if resfile.exists() else {}
    listed = [l.strip() for l in args.list.read_text().splitlines() if l.strip() and not l.startswith('#')]
    results = {k: v for k, v in results.items() if k in listed}   # entries renamed or removed
    resfile.write_text(json.dumps(results, indent=1))
    for g in games:
        print('==', g, flush=True)
        try:
            r = run_game(g, args)
        except Exception as e:  # keep going; record the failure
            r = {'game': g, 'dir': '', 'verdict': 'error', 'detail': repr(e)[:200],
                 'frozen_stock': 0, 'frozen_saroo': 0, 'first_diff': ''}
        results[g] = r
        resfile.write_text(json.dumps(results, indent=1))
        print('  ', r['verdict'], r['detail'], flush=True)
    lines = ['# Sample run: our CD firmware vs Mednafen\'s CD block', '',
             f'{args.seconds} s headless, Start pressed at {", ".join(PRESSES)}; '
             f'ours {AUTH_SHIFT["saroo"]} s later throughout (disc authentication time).', '',
             '| Game | Verdict | Detail | Frozen at end (stock / ours) | First log difference |',
             '|---|---|---|---|---|']
    for g in [l.strip() for l in args.list.read_text().splitlines() if l.strip() and not l.startswith('#')]:
        if g in results:
            r = results[g]
            lines.append(f"| {g} | {r['verdict']} | {r['detail']} | {r['frozen_stock']} / {r['frozen_saroo']} s | "
                         f"{r['first_diff'].replace('|', '/')} |")
    (args.out / 'summary.md').write_text('\n'.join(lines) + '\n')
    print(args.out / 'summary.md')


if __name__ == '__main__':
    main()
