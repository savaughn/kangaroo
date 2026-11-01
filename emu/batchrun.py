#!/usr/bin/env python3
"""Run Saturn games through both CD backends and write a regression summary."""
import argparse
from datetime import date
from pathlib import Path
import subprocess

import cdbdiff
import images
import shotcheck


def game_status(folder, seconds):
    shots = [folder / f'shot_{s}.png' for s in seconds]
    shots = [p for p in shots if p.exists()]
    if not shots:
        return 'missing shots'
    last = shots[-1]
    if shotcheck.blackness(last) < 12:
        return 'hang (black)'
    if len(shots) >= 2 and shotcheck.distance(shots[-2], last) <= 6:
        return 'hang (unchanged)'
    return 'pass'


def run_game(game, args, root):
    cue = images.cue_for(game, args.library, args.scratch)
    game_dir = root / cue.parent.name
    outputs = {}
    for backend in ('saroo', 'stock'):
        out = game_dir / backend
        out.mkdir(parents=True, exist_ok=True)
        cmd = [str(args.ssrun), '--backend', backend, '--cue', str(cue),
               '--seconds', str(args.seconds), '--shot', ','.join(map(str, args.shots)),
               '--out', str(out)]
        if args.bios:
            cmd += ['--bios', str(args.bios)]
        proc = subprocess.run(cmd, text=True, capture_output=True)
        (out / 'runner.txt').write_text(proc.stdout + proc.stderr)
        if proc.returncode:
            outputs[backend] = f'error ({proc.returncode})'
        else:
            outputs[backend] = game_status(out, args.shots)
    left, right = game_dir / 'saroo/cdb.log', game_dir / 'stock/cdb.log'
    if left.exists() and right.exists():
        diff = cdbdiff.first_difference(cdbdiff.parse(left), cdbdiff.parse(right), args.threshold_ms)
        divergence = diff[0] if diff else 'none'
    else:
        divergence = 'missing log'
    return outputs, divergence


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('games', nargs='*', help='game names')
    p.add_argument('--games-file', type=Path, help='one game per line')
    p.add_argument('--ssrun', type=Path, default=Path(__file__).parent / 'mednafen/ssrun')
    p.add_argument('--library', type=Path, default=images.LIBRARY)
    p.add_argument('--scratch', type=Path, default=images.SCRATCH)
    p.add_argument('--results', type=Path, default=Path(__file__).parent / 'results')
    p.add_argument('--date', default=date.today().isoformat())
    p.add_argument('--bios', type=Path)
    p.add_argument('--seconds', type=int, default=20)
    p.add_argument('--shot', default='5,10,20')
    p.add_argument('--threshold-ms', type=float, default=20)
    args = p.parse_args(argv)
    args.shots = [int(s) for s in args.shot.split(',')]
    games = args.games[:]
    if args.games_file:
        games += [s.strip() for s in args.games_file.read_text().splitlines()
                  if s.strip() and not s.lstrip().startswith('#')]
    if not games:
        p.error('provide games or --games-file')
    root = args.results / args.date
    root.mkdir(parents=True, exist_ok=True)
    lines = [f'# Saturn regression — {args.date}', '', '| Game | Result | SAROO | Stock | First CDB divergence |',
             '| --- | --- | --- | --- | --- |']
    for game in games:
        try:
            outputs, divergence = run_game(game, args, root)
        except (OSError, ValueError) as exc:
            outputs, divergence = {'saroo': 'error', 'stock': 'error'}, str(exc)
        result = ('error' if any(v.startswith('error') for v in outputs.values()) or divergence == 'missing log'
                  else 'hang' if any(v.startswith('hang') for v in outputs.values())
                  else 'diverged' if divergence != 'none' else 'pass')
        safe = lambda s: str(s).replace('|', r'\|').replace('\n', ' ')
        lines.append(f"| {safe(game)} | {result} | {safe(outputs['saroo'])} | {safe(outputs['stock'])} | {safe(divergence)} |")
    path = root / 'summary.md'
    path.write_text('\n'.join(lines) + '\n')
    print(path)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
