#!/usr/bin/env python3
"""Compare firmware CD-block text logs. Exit 1 when they diverge."""
import argparse
import difflib
from dataclasses import dataclass
from pathlib import Path
from statistics import median


@dataclass
class Row:
    line: str
    number: int
    ms: int
    kind: str
    command: tuple = ()
    response: tuple | None = None
    raised: int | None = None
    before: int | None = None
    repeats: int = 1

    @property
    def poll(self):
        return self.kind == "command" and self.command[0] >> 8 == 0

    @property
    def status(self):
        return None if self.response is None else self.response[0] >> 8

    @property
    def key(self):
        return self.command


def parse(path):
    rows = []
    for lineno, line in enumerate(Path(path).read_text(errors="replace").splitlines(), 1):
        s = line.strip()
        if not s or s.startswith("#"):
            continue
        parts = s.split()
        try:
            number = int(parts[0]); sec, frac = parts[1].split(".")
            ms = int(sec) * 1000 + int(frac.ljust(3, "0")[:3])
            if parts[2] == "event":
                if len(parts) != 7:
                    raise ValueError("event needs four words")
                row = Row(line, number, ms, "event")
            else:
                command = tuple(int(x, 16) for x in parts[2:6])
                if len(command) != 4 or parts[6] != ">":
                    raise ValueError("invalid command")
                if parts[7] == "...":
                    if parts[8:10] != ["(never", "finished)"]:
                        raise ValueError("invalid unfinished command")
                    row = Row(line, number, ms, "command", command,
                              before=int(parts[10], 16), repeats=int(parts[11][1:]))
                else:
                    if len(parts) != 14:
                        raise ValueError("command needs four response words and HIRQ fields")
                    row = Row(line, number, ms, "command", command,
                              tuple(int(x, 16) for x in parts[7:11]),
                              int(parts[11], 16), int(parts[12], 16), int(parts[13][1:]))
            rows.append(row)
        except (ValueError, IndexError) as exc:
            raise ValueError(f"{path}:{lineno}: {exc}: {line}") from exc
    return rows


def anchors(rows):
    return [r for r in rows if r.kind == "command" and not r.poll]


def polls_between(rows, start, end):
    states = []
    for row in rows:
        if start < row.ms <= end and row.poll and row.status is not None:
            if not states or states[-1][0] != row.status:
                states.append((row.status, row))
    return states


def context(rows, row, label):
    if row is None:
        return f"{label}: end of log"
    index = rows.index(row)
    return "\n".join([f"{label} (±5 lines):"] +
                     [("=> " if i == index else "   ") + rows[i].line
                      for i in range(max(0, index - 5), min(len(rows), index + 6))])


def first_difference(left, right, threshold_ms):
    a, b = anchors(left), anchors(right)
    matcher = difflib.SequenceMatcher(None, [r.key for r in a], [r.key for r in b], autojunk=False)
    previous = None
    for tag, i, ie, j, je in matcher.get_opcodes():
        if tag != "equal":
            return f"command sequence: {tag}", a[i] if i < len(a) else None, b[j] if j < len(b) else None
        for x, y in zip(a[i:ie], b[j:je]):
            if previous:
                px, py = previous
                sx = polls_between(left, px.ms, x.ms)
                sy = polls_between(right, py.ms, y.ms)
                if [s for s, _ in sx] != [s for s, _ in sy]:
                    return f"status poll transitions: {[hex(s) for s, _ in sx]} vs {[hex(s) for s, _ in sy]}", (sx[0][1] if sx else x), (sy[0][1] if sy else y)
                delta = abs((x.ms - px.ms) - (y.ms - py.ms))
                if delta > threshold_ms:
                    return f"timing gap differs by {delta} ms (threshold {threshold_ms} ms)", x, y
            if x.response is None or y.response is None:
                if x.response != y.response:
                    return "unfinished command", x, y
            else:
                if x.status != y.status:
                    return f"status byte: {x.status:02x} vs {y.status:02x}", x, y
                if x.response != y.response:
                    return f"response: {x.response} vs {y.response}", x, y
                if x.raised != y.raised:
                    return f"raised HIRQ: {x.raised:04x} vs {y.raised:04x}", x, y
            previous = x, y
    if previous:
        px, py = previous
        sx = polls_between(left, px.ms, float('inf'))
        sy = polls_between(right, py.ms, float('inf'))
        if [s for s, _ in sx] != [s for s, _ in sy]:
            return f"trailing status poll transitions: {[hex(s) for s, _ in sx]} vs {[hex(s) for s, _ in sy]}", (sx[0][1] if sx else px), (sy[0][1] if sy else py)
    return None


def summary(rows, name):
    by_type = {}
    for row in rows:
        if row.kind != "command":
            continue
        key = row.command[0] >> 8
        by_type.setdefault(key, []).append(row)
    print(f"{name}: {len(rows)} rows")
    print("cmd  count  median gap ms  first ms  last ms")
    for key, group in sorted(by_type.items()):
        gaps = [b.ms-a.ms for a, b in zip(group, group[1:])]
        gap = f"{median(gaps):.1f}" if gaps else "-"
        print(f"{key:02x}  {sum(r.repeats for r in group):5d}  {gap:>13}  {group[0].ms:8d}  {group[-1].ms:7d}")


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("left"); p.add_argument("right")
    p.add_argument("--threshold-ms", type=float, default=20)
    p.add_argument("--summary", action="store_true")
    args = p.parse_args(argv)
    left, right = parse(args.left), parse(args.right)
    if args.summary:
        summary(left, args.left); print(); summary(right, args.right)
        return 0
    diff = first_difference(left, right, args.threshold_ms)
    if diff is None:
        print("No divergence in aligned commands or status transitions")
        return 0
    reason, x, y = diff
    print(f"First divergence: {reason}")
    print(context(left, x, args.left)); print(context(right, y, args.right))
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
