#!/usr/bin/env python3
"""Build the full Rayearth movie-loop subtitle candidate, without CUES/VBlank.

Usage: python3 build.py --image JP.cue --out /tmp/rayearth-movie
No firmware or SD-card files are modified.
"""
import argparse
import json
from pathlib import Path
import subprocess


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--image', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    args = ap.parse_args()
    here = Path(__file__).resolve().parent
    root = here.parents[4]
    runtime = root / 'tools/trans/runtime'
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    cc = root / 'toolchain/sh-elf/bin/sh-elf-gcc'
    prefix = root / 'toolchain/sh-elf/bin'

    def run(*argv):
        subprocess.run([str(a) for a in argv], check=True)

    objects = []
    for name, source, extra in (
        ('entry', runtime / 'entry.S', ['-D_vblank_install=_movie_install']),
        ('patch', runtime / 'patch.c', []),
        ('overlay', runtime / 'vblank.c', []),
        ('movie', here / 'movie.c', []),
    ):
        obj = out / (name + '.o')
        run(cc, '-m2', '-Os', '-std=c99', '-fno-builtin', *extra,
            '-c', source, '-o', obj)
        objects.append(obj)
    elf, blob = out / 'entry.elf', out / 'entry.bin'
    run(cc, '-m2', '-nostartfiles', '-nostdlib', '-T', runtime / 'ldscript',
        *objects, '-lgcc', '-o', elf)
    run(prefix / 'sh-elf-objcopy', '-O', 'binary', elf, blob)
    nm = subprocess.check_output([str(prefix / 'sh-elf-nm'), '-n', str(elf)], text=True)
    symbols = {r[2]: int(r[0], 16) for line in nm.splitlines()
               if len(r := line.split()) == 3}
    # Only the movie-loop call-site literals change, not library entry points.
    hooks = (
        (0x0602d1a0, 0x060ac8d4, '_movie_open'),
        (0x0602d2d8, 0x060ac0d6, '_movie_start'),
        (0x0602d2e8, 0x060ac498, '_movie_complete'),
        (0x0602d2fc, 0x060abb84, '_movie_destroy'),
    )
    manifest = '\n'.join([
        'image = ' + json.dumps(str(args.image.resolve())),
        'blob = ' + json.dumps(str(blob)),
        'symbol_elf = ' + json.dumps(str(elf)),
        'overlay_test = true',
        'script = ' + json.dumps(str(here.parent / 'script.csv')),
    ]) + '\n'
    for addr, original, symbol in hooks:
        manifest += (f'\n[[patch]]\naddress = "0x{addr:08x}"\n'
                     f'original_hex = "{original:08x}"\n'
                     f'new_hex = "{symbols[symbol]:08x}"\n')
    config = out / 'movie.toml'
    config.write_text(manifest)
    pack = out / 'rayearth-movie.eng'
    run(root / 'tools/trans/trans', 'build', config, '-o', pack)
    run(root / 'tools/trans/trans', 'check', pack, args.image.resolve())
    print(pack)


if __name__ == '__main__':
    main()
