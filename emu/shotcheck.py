#!/usr/bin/env python3
"""Compare Saturn screenshots with image hash and saved references (Pillow only)."""
import argparse
from pathlib import Path
from PIL import Image, ImageStat

REFS = Path(__file__).resolve().parent / 'refs'


def dhash(path):
    with Image.open(path) as source:
        image = source.convert('L').resize((9, 8), Image.Resampling.LANCZOS)
    pixels = list(image.getdata())
    return sum((pixels[y*9+x] > pixels[y*9+x+1]) << (y*8+x)
               for y in range(8) for x in range(8))


def distance(a, b):
    return (dhash(a) ^ dhash(b)).bit_count()


def blackness(path):
    with Image.open(path) as source:
        image = source.convert('RGB').resize((64, 64))
    return max(ImageStat.Stat(image).mean)


def compare(path, previous=None, reference=None, threshold=6):
    result = {'black': blackness(path) < 12}
    if previous:
        result['previous_distance'] = distance(path, previous)
        result['unchanged'] = result['previous_distance'] <= threshold
    if reference:
        result['reference_distance'] = distance(path, reference)
        result['matches_reference'] = result['reference_distance'] <= threshold
    return result


def reference(game, label):
    if '/' in game or '..' in game or '/' in label or '..' in label:
        raise ValueError('game and label must be simple names')
    return REFS / game / f'{label}.png'


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('shot', type=Path)
    p.add_argument('--previous', type=Path)
    p.add_argument('--game')
    p.add_argument('--label')
    p.add_argument('--save-reference', action='store_true')
    p.add_argument('--threshold', type=int, default=6)
    a = p.parse_args(argv)
    ref = reference(a.game, a.label) if a.game and a.label else None
    if a.save_reference:
        if ref is None:
            p.error('--save-reference needs --game and --label')
        ref.parent.mkdir(parents=True, exist_ok=True)
        with Image.open(a.shot) as im:
            im.save(ref)
        print(ref)
        return 0
    result = compare(a.shot, a.previous, ref if ref and ref.exists() else None, a.threshold)
    print(' '.join(f'{k}={v}' for k, v in result.items()))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
