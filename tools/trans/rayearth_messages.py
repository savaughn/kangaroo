#!/usr/bin/env python3
"""Pair indexed JP/US Rayearth message records for translation research."""
import argparse
import csv
import pathlib
import re
import runpy
import struct
import sys


Disc = runpy.run_path(str(pathlib.Path(__file__).with_name('trans')))['Disc']


def message_file(image, name):
    disc = Disc(image)
    files = {n.upper(): (fad, size) for n, fad, size in disc.files()}
    try:
        fad, size = files[name.upper()]
    except KeyError as exc:
        raise ValueError(f'{name} is not on {image}') from exc
    data = disc.file_bytes(fad, size)
    if len(data) < 16 or struct.unpack_from('>I', data)[0] != 12:
        raise ValueError(f'{name}: unknown message header')
    # The table stores offsets relative to byte 12, not file offsets.
    first = struct.unpack_from('>I', data, 12)[0] + 12
    graphics = struct.unpack_from('>I', data, 4)[0] + 12
    if first < 16 or first > graphics or (first - 12) % 4:
        raise ValueError(f'{name}: invalid pointer table')
    count = (first - 12) // 4
    offsets = tuple(o + 12 for o in struct.unpack_from(f'>{count}I', data, 12))
    if any(o < first or o > graphics for o in offsets) or tuple(sorted(offsets)) != offsets:
        raise ValueError(f'{name}: invalid message offsets')
    return [(offsets[i], data[offsets[i]:(offsets[i + 1] if i + 1 < count else graphics)])
            for i in range(count)]


def english_text(record):
    # US records mix printable ASCII with control bytes and line terminators.
    pieces = re.findall(rb'[\x20-\x7e]{2,}', record)
    return ' '.join(piece.decode('ascii').strip(' }"') for piece in pieces if piece.strip(b' }"'))


def main():
    p = argparse.ArgumentParser()
    p.add_argument('japanese_cue')
    p.add_argument('us_cue')
    p.add_argument('--file', default='WINMSG.BIN')
    args = p.parse_args()
    jp = message_file(args.japanese_cue, args.file)
    us = message_file(args.us_cue, args.file)
    if len(jp) != len(us):
        raise ValueError(f'entry counts differ: JP {len(jp)}, US {len(us)}')
    out = csv.writer(sys.stdout)
    out.writerow(('id', 'japanese', 'english', 'note'))
    for i, ((jp_off, jp_record), (us_off, us_record)) in enumerate(zip(jp, us)):
        out.writerow((f'{args.file}:{i}', jp_record.hex(), english_text(us_record),
                      f'JP {jp_off:#x}; US {us_off:#x}; JP is glyph codes, not decoded text'))


if __name__ == '__main__':
    main()
