#!/usr/bin/env python3
"""Find and extract Saturn disc image ZIPs. Prints the resulting CUE path.

The ZIPs are looked for in the folder named by SATURN_IMAGE_LIBRARY
(default ~/saturn-images)."""
import argparse
import os
from pathlib import Path
from zipfile import ZipFile

LIBRARY = Path(os.environ.get('SATURN_IMAGE_LIBRARY') or Path.home() / 'saturn-images')
SCRATCH = Path.home() / 'saturn-scratch'


def matches(name, library=LIBRARY):
    files = [p for p in library.glob('*.zip') if name.casefold() in p.stem.casefold()]
    return sorted(files, key=lambda p: (p.stem.casefold() != name.casefold(),
                                        not p.stem.casefold().endswith(name.casefold()),
                                        len(p.stem), p.name.casefold()))


def cue_for(name, library=LIBRARY, scratch=SCRATCH):
    found = matches(name, library)
    if not found:
        raise FileNotFoundError(f'No ZIP matching {name!r} in {library}')
    if len(found) > 1 and not found[0].stem.casefold().endswith(name.casefold()):
        raise ValueError('Ambiguous name: ' + ', '.join(p.stem for p in found[:12]))
    archive = found[0]
    target = scratch / archive.stem
    existing = sorted(target.rglob('*.cue')) if target.exists() else []
    if existing:
        return existing[0]
    target.mkdir(parents=True, exist_ok=True)
    with ZipFile(archive) as z:
        cues = []
        for info in z.infolist():
            dest = (target / info.filename).resolve()
            if not dest.is_relative_to(target.resolve()):
                raise ValueError(f'Unsafe ZIP path: {info.filename}')
            if info.filename.lower().endswith('.cue'):
                cues.append(dest)
            z.extract(info, target)
    if not cues:
        raise ValueError(f'No CUE in {archive}')
    return sorted(cues)[0]


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('name', nargs='?', help='game name or unique substring')
    p.add_argument('--list', action='store_true', help='list matching games')
    p.add_argument('--library', type=Path, default=LIBRARY)
    p.add_argument('--scratch', type=Path, default=SCRATCH)
    a = p.parse_args(argv)
    if not a.name and not a.list:
        p.error('provide a game name or --list')
    if a.list:
        for path in matches(a.name or '', a.library):
            print(path.stem)
        return 0
    print(cue_for(a.name, a.library, a.scratch))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
