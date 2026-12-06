# Kangaroo translation pack loader

Kangaroo contains the game-independent MCU loader for `.lang` translation
packs. Translation source code, scripts, fonts, build tools, and game
research live in the separate private
[roo.lang repository](https://github.com/savaughn/roo.lang).
A normal Kangaroo firmware build does not build or require translation packs.

## Current behavior

The loader supports games booted from SD-card images. Unless the game has a
saved choice (below), it finds a pack next
to the selected `.cue` or `.iso`, using the same base name and `.lang`
extension. If that pack is absent or rejected, it tries
`/SAROO/TRANS/<product-id>_<version>.lang`, removing spaces from the product
and version fields. `/SAROO/TRANS` is reserved for physical-disc translations.
For a physical disc the lookup is `<product-id>_<version>.lang`, then
`<product-id>.lang` (for example `GS-9018.lang`) if the first is missing or
refused, then packs beside SD images as before. A version-named pack therefore
wins over a product-only one when both are present.

The extension is `.lang` for every language. It does not name the pack's
language, and the loader does not read one.

The loader checks the product/version, boot-sector CRC, first-read-file
CRC, entry bytes, and any sector-replacement checksums. It copies a valid
pack's code and data to cartridge RAM at Saturn address `0x02800000`
(MCU address `0x61800000`). As the game reads its entry sector, the loader
checks the original 12 bytes again and replaces them with a jump to the
pack. The pack's own Saturn code restores the entry and installs any
per-game hooks. Those hooks and rendering choices are not part of firmware.

Optional pack sections provide movie/audio cue signals and replacement
sectors. Invalid or mismatched packs are not activated. No-pack boot follows
the normal drive path. A second language for a game is another pack file in
the game's directory, chosen in the picker below. A pack with a `DISC` section can also run from a physical disc, without its
replaced sectors or cues: see [REAL_DISC_PACKS.md](REAL_DISC_PACKS.md).

A pack may also carry a `VARS` section listing several pressings or discs of
one game. For a physical disc the menu (`disc_pack`) writes the disc's IP CRC
after the 16 identity bytes at `MSG_ADDR` and calls `MC_PACK_DISC` with
argument 1. The MCU compares those 20 bytes with the pack's own `MTCH`, then
with each `VARS` record in order; the first equal record's `MTCH` and `ENTR`
are returned and its index is written, big-endian, to the pack's variant word.
With argument 1 the 20-byte compare also applies to a pack without `VARS`, so
a version-named pack for a different disc with the same product and version is
refused and the lookup falls through to `<product-id>.lang`. Argument 0 (an
older menu) compares 16 bytes. A variant word offset outside `BLOB` refuses the
pack before `BLOB` is copied. The `VARS` layout is in roo.lang
`docs/FORMAT.md`; the design and its status are in roo.lang
`docs/MULTI_REVISION_PACKS.md`. The cartridge loader (`cartloader/`) does not
read `VARS` and treats such a pack as variant 0 only.

An SD image picks its variant the same way, without the menu's help, because
the MCU reads the image itself. The whole identity check (product and version,
IP CRC, first-read CRC, entry bytes) runs against the pack's own `MTCH` and
`ENTR`, then against each `VARS` record in order. The first record that passes
is used and its index is written to the variant word once `BLOB` is copied. No
record passes: the pack is refused. Such a pack needs no `DISC` section.

A `VMAP` section gives each variant its own run table and `XTND` count, so
pressings whose files sit at different sectors share one pack. It holds one
12-byte record per `VARS` record: the offset of that variant's run records
within `FMAP`, the run count, and the number of sectors to append to track 1
(0 for none). The replacement sectors stay in `FMAP` and runs of different
variants may point at the same data. Only the selected variant's runs are
checked and served. With `VMAP` the `XTND` section is not read. Without it
every variant uses the plain `FMAP` table and the `XTND` section. A `VMAP`
whose length is not 12 bytes per `VARS` record, or a table that does not fit
in `FMAP`, refuses the pack. The verified-sector marker in
`/SAROO/trans-verified` is named from the pack's path and the image's IP CRC,
so each pressing is verified once. Markers written by older firmware are not
found, and each pack is verified once more. `emu/vars_test.py` tests the
physical-disc path and `emu/vmap_test.py` the SD-image variants and `VMAP`.

Implementation: [mcu/trans.c](mcu/trans.c), its declarations in
[mcu/fw.h](mcu/fw.h), and the existing boot/read/play integration in the MCU.
The headless Mednafen runner supports `--pack` to test a supplied pack.

## Choosing a pack per game

Z on a game in the menu opens a picker (see [README.md](README.md)). The MCU
lists the packs that match the game, and the choice is saved in
`/SAROO/trans.txt`, one line per game:

    <image path below /SAROO/ISO> = none | adjacent | sd:<pack file name> | <legacy TRANS pack file name>

For example `Test Game/test.cue = sd:alt.lang`. `none` loads no pack and the
menu shows no pack check. `adjacent` means the pack next to the image, and a
`sd:<name>` means that pack in the same category/game directory as the image.
The bare-name form remains supported for choices saved by older firmware and
means `/SAROO/TRANS/<name>`. Names must end in `.lang`, with no path, and be at
most 62 bytes. A game with no line, or with a malformed one,
is Automatic: the search above. The last valid line for a game wins. Blank lines
are dropped when the file is rewritten; comments and lines for other games
stay as written.

A chosen pack is the only one tried: if it is rejected, no other pack is loaded.
If the chosen file is gone, the loader logs `trans: chosen pack <path> is gone,
using automatic` and searches as for Automatic. `trans.txt` is read up to
8192 bytes, and the picker refuses to save a file that would pass that. The
picker writes the new file as `/SAROO/trans.tmp`, then removes `trans.txt`
and renames the temp file over it, because FatFs's `f_rename` does not
replace. If power fails between those two steps, only `trans.tmp` is left, and
the loader reads it when `trans.txt` is missing.

**Which packs are listed.** The picker runs the loader's own checks on each
candidate (`trans_open` with `list_only`): the header and sections, the `CUES`
and `FILE`/`FMAP` tables, then the product/version, IP CRC, first-read CRC and
entry bytes against the game's disc. It does not read the replacement sectors
or copy `BLOB`, so a listed pack can still be rejected at load if a
replacement sector is damaged. The IP and first-read CRCs are computed once per
listing, because packs for one disc share them; the first-read check reads the
game's first file, so a listing takes a few seconds for a large file.
Candidates are all matching `.lang` files in the image's category/game directory,
including its adjacent-basename pack.
The list stops at 16 (adjacent first). If a saved pack is not listed
because of the cap, it replaces the last entry so the saved choice is shown.

A game that is not mounted is opened for the listing and closed again. If a
different game is mounted, or a pack is active, the MCU refuses the listing.
The menu has no game mounted when it shows the picker.

The MCU commands are `MC_TPICK_LIST` (0x010d, game index, reply at
`TPICK_ADDR`, Saturn `0x220a2000`, layout in `mcu/fw.h`) and `MC_TPICK_SET`
(0x010e, index | choice << 9: 0 Automatic, 1 None, 2+i the i-th listed pack of
the last listing). `fwtest.py` covers listing, saving, replacing, None,
Automatic, the stale and mismatched pack, the cap and the size bound, with
valid minimal packs built by `emu/mkfwdisc.py` (`make_pack`).

## Format contract (versions 1 and 2)

Version 2 differs from version 1 in one way: `FMAP` replaces `FILE`, so a pack
can replace thousands of sectors. Every other section is unchanged. A pack
that needs at most 256 sectors may stay version 1.

Container integers are little-endian. Saturn executable bytes and embedded
runtime tables are already in the byte order expected by the SH-2 code.
The existing `SRTR` magic is preserved for compatibility.

The 12-byte header is:

| Offset | Type | Meaning |
|---|---|---|
| 0 | 4 bytes | ASCII `SRTR` |
| 4 | u16 | Format version, 1 or 2 |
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
| `FILE` (optional, version 1 only) | u32 record count (at most 256), records of u32 sector FAD, source CRC32, replacement CRC32, and payload-relative data offset, followed by 2048-byte replacement sector data |
| `FMAP` (optional, version 2 only) | See below |

IP CRC32 covers the 2048-byte data of FADs 150–165. The first-read CRC32
covers its declared byte length. The loader currently accepts an entry in
high work RAM (`0x06000000` through `0x060fffff`), with an even address and
all 12 patched bytes within one sector. It bounds the first-read file at
32 MiB. Replacement sectors must have unique FADs and cannot replace the
entry sector.

### `FMAP`

`FMAP` describes runs of contiguous replaced sectors. All integers are
little-endian and offsets are relative to the start of the `FMAP` payload.

| Offset | Type | Meaning |
|---|---|---|
| 0 | u32 | Run count, 1 to 512 |
| 4 | 20 bytes each | Run records |
| after the records | 2048 bytes per sector | Replacement data |

| Record offset | Type | Meaning |
|---|---|---|
| 0 | u32 | First FAD of the run |
| 4 | u32 | Sector count, at least 1 |
| 8 | u32 | Offset of the run's replacement data |
| 12 | u32 | CRC32 of the run's original 2048-byte sector data, concatenated in FAD order |
| 16 | u32 | CRC32 of the run's replacement data |

The loader rejects the whole pack unless all of these hold:

- Runs are in strictly ascending FAD order and do not overlap.
- No run contains the entry sector, and every sector is on a data track.
- Each run's data lies inside the section, after the record table.
- The pack file offset of each run's data (section offset + data offset) is a
  multiple of 512. FatFs then reads directly instead of through its one-sector
  window. Aligning to 2048 is also fine.
- Both CRC32 values match. Both are computed as for `MTCH`, across the whole
  run, so a run's checksum is not the same as its sectors' version 1 checksums.

Adjacent runs are allowed but waste table entries, so builders should merge
them when their data is also adjacent. A builder that has more than 512 runs
must merge or drop some; the limit is what MCU RAM reserves (12 bytes per run).
There is no separate limit on total sectors. `BLOB`'s 8 MiB limit does not apply
to `FMAP`, because replacement data stays on the SD card and is never loaded.

### `XTND`

`XTND` (version 2 only, 4 bytes: u32 count N, 1 to 262,144) appends N sectors
to track 1 of an SD image, for packs whose files no longer fit the original
data track. When the pack activates, `disc_extend(N)` moves every later
track (pregap, INDEX 01 and stored range) and the leadout N sectors later;
their file offsets are unchanged, so CD-DA plays as before at the new FADs.
`disc_read` serves FADs from track 1's `store_end` for N sectors as
zero-filled Mode 1 sectors and passes them through the FMAP lookup, so runs
there verify against zero data. The shift is applied before the runs are
verified and before the menu hands the disc to the BIOS, so the console reads
a TOC with the longer track 1. `trans_reset` and `disc_open` undo it. The
loader rejects `XTND` in a version 1 pack, with the wrong length, on a
physical-disc boot, or when the leadout would pass 99:58:00. Firmware without
this support ignores the section, then rejects the pack because the appended
runs are not on a data track, so the game boots unmodified.

### Version handling

| Pack | Current loader | Older loader |
|---|---|---|
| Version 1 with `FILE` | Accepted, same rules as before | Accepted |
| Version 1 with `FMAP` | `FMAP` ignored as an unknown section | Same |
| Version 2 with `FMAP` | Accepted | Rejected by the version check, and the game boots unmodified |
| Version 2 with `FILE` | Rejected | Rejected |
| Version 2 with neither | Accepted | Rejected |

A version 2 pack on old firmware therefore boots the untranslated game, rather
than a mix of old and new text.

### Load and read behavior

Before boot the loader reads and checks every original and replacement sector,
then copies `BLOB`. A mismatch at any point leaves the pack inactive. It logs
`trans: loaded <path>, <bytes> bytes, <runs> runs, <sectors> sectors, <ms> ms`,
on the UART, and `event ff23 <ms> <sectors>` (`ffff`: no pack active) in
`/SAROO/fw_bootlog.txt`, which is written when the menu comes back up. Load time
grows with the replaced sectors, because the check reads both copies of each
one: a 10,805-sector pack took 16.4 s on a physical Saturn, about 1.5 ms per
sector, so 3,293 sectors should take about 5 s. The check is deliberately full.
A whole-game pack such as Grandia disc 1 (102,299 sectors) should take about
2.5 minutes on its first load; later loads use the verified-pack cache.

During play, a replaced sector costs one extra 2048-byte SD read on the drive
thread, from a pack file kept open for the session. Sector data is not
re-checksummed at read time, for either version, since it was checked at load.
If a read fails, the original sector is served and the failure is logged.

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
