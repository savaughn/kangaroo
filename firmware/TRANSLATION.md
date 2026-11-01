# Kangaroo translation pack loader

Kangaroo contains the game-independent MCU loader for `.eng` translation
packs. Translation source code, scripts, fonts, build tools, and game
research live in the separate private
[roo.lang repository](https://github.com/savaughn/roo.lang).
A normal Kangaroo firmware build does not build or require translation packs.

## Current behavior

The loader supports games booted from SD-card images. It finds a pack next
to the selected `.cue` or `.iso`, using the same base name and `.eng`
extension. If that pack is absent or rejected, it tries
`/SAROO/TRANS/<product-id>_<version>.eng`, removing spaces from the product
and version fields. The `/SAROO` directory remains the cartridge's on-card
layout even though this firmware is named Kangaroo.

The loader checks the product/version, boot-sector CRC, first-read-file
CRC, entry bytes, and any sector-replacement checksums. It copies a valid
pack's code and data to cartridge RAM at Saturn address `0x02800000`
(MCU address `0x61800000`). As the game reads its entry sector, the loader
checks the original 12 bytes again and replaces them with a jump to the
pack. The pack's own Saturn code restores the entry and installs any
per-game hooks. Those hooks and rendering choices are not part of firmware.

Optional pack sections provide movie/audio cue signals and replacement
sectors. Invalid or mismatched packs are not activated. No-pack boot follows
the normal drive path. Real-disc translation boot, other language extensions,
and a menu switch for pack selection are not implemented by this loader.

Implementation: [mcu/trans.c](mcu/trans.c), its declarations in
[mcu/fw.h](mcu/fw.h), and the existing boot/read/play integration in the MCU.
The headless Mednafen runner supports `--eng` to test a supplied pack.

## Version 1 format contract

Container integers are little-endian. Saturn executable bytes and embedded
runtime tables are already in the byte order expected by the SH-2 code.
The existing `SRTR` magic is preserved for compatibility.

The 12-byte header is:

| Offset | Type | Meaning |
|---|---|---|
| 0 | 4 bytes | ASCII `SRTR` |
| 4 | u16 | Format version, currently 1 |
| 6 | u16 | Section count, at most 16 |
| 8 | u32 | Total file size |

Each 12-byte section descriptor contains a four-byte ASCII tag, a u32 file
offset, and a u32 byte length. Sections must be nonempty and inside the file,
after the header and descriptor table.

| Section | Payload |
|---|---|
| `MTCH` (required, 32 bytes) | 16 raw product/version bytes from IP offset `0x20`, followed by u32 IP CRC32, first-read CRC32, first-read starting FAD, and first-read byte size |
| `ENTR` (required, 24 bytes) | u32 entry-sector FAD, u16 offset within its data, u16 reserved, u32 Saturn entry address, and 12 original entry bytes |
| `BLOB` (required) | u32 load address (`0x02800000`), u32 byte size, and that many code/data bytes; maximum 8 MiB |
| `CUES` (optional) | u32 cue-word offset within BLOB, u32 record count (at most 64), then records of u32 start FAD, exclusive end FAD, and nonzero cue ID |
| `FILE` (optional) | u32 record count (at most 256), records of u32 sector FAD, source CRC32, replacement CRC32, and payload-relative data offset, followed by 2048-byte replacement sector data |

IP CRC32 covers the 2048-byte data of FADs 150–165. The first-read CRC32
covers its declared byte length. The loader currently accepts an entry in
high work RAM (`0x06000000` through `0x060fffff`), with an even address and
all 12 patched bytes within one sector. It bounds the first-read file at
32 MiB. Replacement sectors must have unique FADs and cannot replace the
entry sector.

`CUES` reserves eight bytes inside BLOB for a big-endian cue ID and frame
word. The MCU sets the ID and resets the frame to zero on a matching
file-sector or CD-audio play event. The pack decides how to use that signal;
not every pack uses cues.

The roo.lang builder also emits a `PTCH` section for its Saturn runtime.
Kangaroo does not interpret it: the builder embeds the runtime's patch table
in BLOB and sets its pointer before packaging. Unknown valid sections are
ignored by the current loader. Dialogue and subtitle tables likewise belong
to the pack's runtime, not the MCU format parser.

## Compatibility and maintenance

New translations normally need only a new pack in roo.lang. Changing the
container version, supported load addresses, section behavior, or loader
limits requires coordination with Kangaroo. Keep the compiler and loader
consistent and test matching, mismatched, and absent packs.

The cartridge RAM mapping is shared infrastructure, but execution from that
memory and graphics availability still need validation per game. This loader
is game-independent; it does not guarantee every pack works with every game.

The original design proposals, translation progress history, and Rayearth
hardware investigation moved to roo.lang's `docs/` and `games/rayearth/`.
