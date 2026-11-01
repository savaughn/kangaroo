#!/usr/bin/env python3
"""Create real-drive timing ranges from run2 and check a firmware cdb.log."""
import argparse
import json
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent.parent / 'emu'))
import analyze
import cdbdiff


def ranges(value, fraction=0.25, floor=10):
    pad = max(floor, value * fraction)
    return [round(max(0, value-pad), 1), round(value+pad, 1)]


def build(binary):
    log = analyze.Log(binary)
    seeks, busy = [], []
    previous = 150
    targets = [2150, 223592, 166, 466]
    for n, target in enumerate(targets, 1):
        ev = log.scenario(analyze.TAGS.index(f'seek{n}'))
        track = analyze.status_track(log, ev)
        pause = next(t for t, s in track if s == 'PAUSE')
        seek = next((t for t, s in track if s == 'SEEK'), None)
        if seek is not None:
            busy.append(seek)
        seeks.append({'distance': abs(target-previous), 'target': target,
                      'measured_ms': round(pause, 1), 'range_ms': ranges(pause)})
        previous = target
    ev = log.scenario(analyze.TAGS.index('cdda'))
    track = analyze.status_track(log, ev)
    play_command = next(e for e in ev if e[1] == analyze.EV_CMD and e[4] >> 8 == 0x10)
    pend_at = log.ms(analyze.rising(ev, analyze.HIRQ_PEND)[0] - ev[0][0])
    busy.append(next(t for t, s in track if s == 'SEEK'))
    command_to_pend = pend_at - log.ms(play_command[0] - ev[0][0])
    return {'source': 'run2/cdt_real.bin', 'seek': seeks,
            'busy_ms': {'measured': [round(v, 1) for v in busy],
                        'range': ranges(min(busy), 0.0, 10)[:1] + ranges(max(busy), 0.0, 10)[1:]},
            'play_to_pend_ms': {'measured': round(command_to_pend, 1),
                                'range': ranges(command_to_pend, 0.05, 50)}}


def check(path, ref):
    rows = cdbdiff.parse(path)
    issues = []
    previous_target = 150
    for i, row in enumerate(rows):
        if row.kind != 'command' or row.poll:
            continue
        code = row.command[0] >> 8
        following = [r for r in rows[i+1:] if r.kind == 'command']
        following = following[:next((j for j, r in enumerate(following) if not r.poll), len(following))]
        if code in (0x10, 0x11):
            transitions = [r for r in following if r.status is not None and r.status != 0]
            if transitions:
                dt = transitions[0].ms-row.ms
                lo, hi = ref['busy_ms']['range']
                if not lo <= dt <= hi:
                    issues.append(f'line {row.number}: BUSY {dt} ms outside {lo}-{hi} ms')
        if code == 0x11 and (row.command[0] & 0xff) != 0xff:
            target = ((row.command[0] & 0x7f) << 16) | row.command[1]
            pause = next((r for r in following if r.status == 1), None)
            if pause:
                distance = abs(target - previous_target)
                nearest = min(ref['seek'], key=lambda e: abs(e['distance']-distance))
                dt = pause.ms-row.ms
                lo, hi = nearest['range_ms']
                if not lo <= dt <= hi:
                    issues.append(f'line {row.number}: seek {distance} sectors to {target} {dt} ms outside {lo}-{hi} ms')
            previous_target = target
        if code == 0x10:
            pend = next((r for r in following if r.before is not None and r.before & 0x10), None)
            if pend:
                dt = pend.ms-row.ms
                lo, hi = ref['play_to_pend_ms']['range']
                if not lo <= dt <= hi:
                    issues.append(f'line {row.number}: play to PEND {dt} ms outside {lo}-{hi} ms')
    return issues


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--run2', type=Path, default=HERE/'results/run2/cdt_real.bin')
    p.add_argument('--out', type=Path, default=HERE/'results/run2/expected.json')
    p.add_argument('--check', type=Path, metavar='CDB_LOG')
    a = p.parse_args(argv)
    ref = build(a.run2)
    a.out.write_text(json.dumps(ref, indent=2)+'\n')
    if a.check:
        issues = check(a.check, ref)
        print('\n'.join(issues) if issues else 'Timings within measured ranges (where observable)')
        return bool(issues)
    print(a.out)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
