# Translation packs

Goal: put a `.eng` file next to a game's image and the game boots in
English. The same pack should work, as far as it can, with the real disc in
the drive. The first uses are text translations and subtitles.

This is the one place where the firmware patches game memory on purpose.
Everything else stays patch-free: without a pack, or with the pack turned
off in the menu, a game boots exactly as it does today.

Status: the image loader, entry stub, VBlank chain, cue signalling, string
repointing prototype, IPS-to-FILE import, and a Rayearth FMV subtitle drawer
are implemented. Draft English song captions are visible over the Japanese
opening in the emulator. Translated lyrics, in-game dialogue, and real-disc
boot remain open. See
[PROGRESS.md](PROGRESS.md) for verified results and hardware checks.

## What the cart can and can't see

The cart sits on the A-bus. It sees CS0 (cart memory), CS1 (the cart ID)
and CS2 (the CD block, which the MCU emulates). It does not see work RAM,
VDP1 or VDP2. So:

- Replacing **disc data** (files, fonts, FMV with burned-in subtitles) can be
  done in the MCU, by serving different sectors. This only works for images.
- Changing **what is on screen** needs code running on the Saturn: hooks in
  the game's own code that call our code.

This design goes straight to hooks. Sector replacement is used only to plant
the first hook in images, and to swap data files when a pack wants that.

## Where the hook code lives

The FPGA maps CS0 like this (`SAROO/FPGA/SSMaster.v`):

| Saturn address | Use |
|---|---|
| `0x02000000–0x023FFFFF` | menu (`ssfirm.bin`) or `rom:` cart image |
| `0x02400000–0x027FFFFF` | 1 MB / 4 MB RAM cart, when `cart=` asks for one |
| `0x02800000–0x02FFFFFF` | free, 8 MB |
| `0x03000000–0x03FFFFFF` | free, 16 MB, per the FPGA comment (not checked) |

Every cart mode decodes the free 8 MB at `0x02800000` the same way, so
**the pack area is `0x02800000`, up to 8 MB**. The MCU loads the pack's code
and data there before the boot, through its FSMC window. The area is
outside the RAM cart, so packs work with `cart=1m` and `cart=4m` games too.

Hook code runs from the cached alias (`0x02800000`). Data the MCU changes at
run time, such as the subtitle cue word, is read through the cache-through
alias (`0x22800000`).

### Risk: CS0 latency

`DESIGN.md` §1: some games set SCU ASR0 for CS0 with no wait states and
ignore `SS_WAIT`, so CS0 reads can return bad data. Our hook code is read
over that same bus. Ways to handle it, in order of preference:

1. Packs for games that leave ASR0 alone, or set it with waits. The pack
   compiler records the game's ASR0 value. The hook stub checks it at
   install time and logs it.
2. Copy the hot code into a free area of work RAM that the pack declares
   (`ram_copy` in the manifest). This is per game and has to be checked
   game by game.
3. The FPGA SDRAM scheduler in `fpga/`, which meets the deadline in
   simulation and on the six games tried on hardware. It only helps carts
   flashed with that bitstream.

## Getting control after the handover

The stock BIOS boots the game, as it does today. What we need is one moment
after the first-read file is in RAM and before it runs. From there the stub
in the pack area installs the hooks and jumps to the game. The two boot
paths get to that moment in different ways and share everything after it.

### Disc images: patch the first-read file as it is served

1. The menu boots as today: header hidden, SYSRES, stock BIOS.
2. The pack compiler has parsed the image's ISO9660 tree. It knows which
   FADs hold the first-read file and the bytes at its entry point (the
   1st-read address in the IP header).
3. When the drive serves those sectors, the MCU overwrites the first
   12 bytes of the entry point with a jump into the pack area:

   ```
   mov.l  @(1,pc), r0     ; or whichever pc-relative form the alignment needs
   jmp    @r0
   nop
   .long  0x02800000 + stub
   ```

   The pack lists the original bytes. The MCU checks them before patching
   and boots unpatched if they don't match.
4. The game starts. The stub saves registers and puts back the original
   12 bytes. It applies the RAM patch list and purges the SH-2 cache (both
   CPUs, if the patch list touches slave code). Then it jumps back to the
   entry point.

The BIOS is untouched, and nothing in it checks the first-read file. This
is the same kind of change a fan translation's patched image makes.

### Real discs: the menu runs the BIOS boot with one vector redirected

The real CD block serves the data, so the MCU can't patch sectors. SYSRES
clears everything, so nothing installed beforehand survives. So:

1. The menu hands the bus back to the real CD block (as `BOOT_REAL_DISC`
   does), reads the disc's IP header, and looks up
   `/SAROO/TRANS/<product id>_<version>.eng`.
2. **No pack:** reset as today. Pure stock boot.
3. **Pack found:** the MCU loads it into the pack area. The menu calls the
   BIOS's own CD-boot routine without a reset, with one pointer in the
   BIOS's work area redirected. Control comes back to the stub just before
   the BIOS jumps to the first-read file. From there it is the same stub
   and the same patch list as for images.

SAROO boots every game through this BIOS entry (`SAROO/Firm_Saturn/
game_load.c`, the code around `0x060002dc` and `0x06000344`), so it is known
to work across many games. Exactly which pointer to redirect is the first
thing to check on hardware. The BIOS has more than one revision, and SAROO
handles three layouts (`0x06001340`, `0x0600134c`, `0x060013d8`).

What doesn't carry over to real discs:

- Data replacement (the pack's `SECT` and `FILE` sections). A pack that needs
  a replaced font file has to hook the game's file loader instead, and
  patch the data in RAM after each load.
- MCU cue detection for subtitles (see below). The cue has to come from a
  hook on the game's sound or CD-play call instead.

The pack compiler marks each pack as `image-only` or `image+disc` from the
sections it uses. The menu shows that.

## Hooks

All hooks are patches to game code in RAM: address, original bytes, new
bytes. The original bytes are always checked first, so a pack built for
another revision does nothing instead of crashing. Each patch has a trigger:

| Trigger | When it is applied |
|---|---|
| `boot` | by the stub, before the game's first instruction |
| `load <file>` | when the game loads an overlay that holds the code. On images the MCU patches the sectors as served. On real discs a hook on the game's loader re-applies the patch after the load. |
| `vblank` | from our VBlank-out handler, chained in front of the game's |

The game's code is usually patched with `jsr` to a trampoline in the pack
area, which replays the instructions it replaced.

### Text

These are cheapest first. A pack can mix them.

1. **Font tiles, no code hooks.** Most Japanese games draw from a 16×16
   full-width font. Redraw rarely used kanji as two-letter tiles ("th",
   "e "), and write the script in those characters. This doubles the text
   density. The font is replaced by a `FILE` section (images) or a `load`
   patch (real discs).
2. **Repointed strings.** Hook the game's string lookup (message ID →
   pointer) to return pointers into an English table in the pack area.
   This removes the length limit, because the table is in CS0, not in the
   game's RAM. The game's renderer still draws the text, so the font needs
   Latin glyphs: either replace part of the game's font, or add a half-width
   font in the pack area and hook the glyph fetch.
3. **Variable-width font (VWF).** Hook the renderer itself so it advances by
   each glyph's width, and draws from our font in the pack area. It looks
   the best and is the most work. Each game's renderer is different.

The menu already carries a Latin font (`saturn/font_latin.h`). It can be the
starting point for the pack's fonts.

### Subtitles over voice

Shown on a layer the game doesn't use, by our VBlank handler:

- **Cue (images):** the MCU sees every CD-DA play command and the FADs of
  every file read. The pack's `CUES` section maps a track or FAD range to a
  cue ID. When a play or read starts in a mapped range, the MCU writes the
  cue ID and a frame counter to the cue word in the pack area.
- **Cue (real discs):** a hook on the game's play call writes the same word.
- **Drawing:** the VBlank handler reads the cue word. It looks up the lines
  and their start/end times, and draws them on a free VDP2 NBG layer, or as
  VDP1 sprites when every layer is in use. The pack says which layer, its
  priority, its character and palette RAM, and the line layout. The drawing
  code is the same for every game.

## The `.eng` file

### Where the firmware looks

| Boot | Path |
|---|---|
| image | `x.eng` next to `x.cue` or `x.iso` (same base name), then `/SAROO/TRANS/<product id>_<version>.eng` |
| real disc | `/SAROO/TRANS/<product id>_<version>.eng` |

The extension is a language code: `.eng` first, but `.spa` or `.fre` work the
same way. The menu marks games that have a pack, and a button boots without
it.

### Layout

Little-endian, since the MCU parses it. Data that goes into the pack area
is stored big-endian, ready to copy.

```
header    magic "SRTR", format version, language, section count
section table: tag (4 chars), file offset, size
MTCH  product id, version, disc n/m, CRC32 of the IP sectors (FAD 150-165),
      CRC32 of the first-read file. Both must match.
BLOB  load address (default 0x02800000), stub entry offset, code and data.
      Holds the hook code, string tables, fonts and subtitle lines.
ENTR  first-read entry patch: FAD, offset, original bytes. Images only.
PTCH  RAM patches: trigger, address, original bytes, new bytes
SECT  byte patches to served sectors: FAD, offset, original, new. Images only.
FILE  replacement sector ranges: first FAD, count, data. Images only.
CUES  cue triggers: CD-DA track and FAD range, or data FAD range, → cue id
INFO  title, credits, pack version, ASR0 the game sets, image-only flag
```

The MCU reads `MTCH` to decide. It copies `BLOB` to the pack area, and keeps
the `ENTR`/`SECT`/`FILE`/`CUES` indexes in its RAM (sorted by FAD, looked
up in the read path in `disc.c`). It passes `PTCH` to the stub by copying
it to the end of the blob. The Saturn side never parses the file.

## Tooling (Mac)

`tools/trans/`, in Python, plus the SH-2 toolchain from `../toolchain`:

```
trans build game/manifest.toml -o x.eng   # compile a pack
trans check x.eng x.cue                   # match the image, check every original byte
trans dump x.cue                          # ISO tree, first-read file, IP header
trans strings x.cue --at FILE:offset ...  # pull a string table out as CSV
trans import-ips x.eng x.cue --file DATA.BIN patch.ips -o patched.eng
tools/trans/ocr shot_020.0.png --expect "PLAY PACHINKO"
```

What a translator edits:

- `script.csv`: `id, japanese, english, note`. One row per string or
  subtitle line. Subtitles add `cue, start, end`.
- `font.png`: the glyph sheet, with widths, for VWF.

What the hacker writes, once per game:

- `manifest.toml`: product ID and checksums, text encoding (Shift-JIS or the
  game's own table), where the string tables and pointers are, any
  compression, the patch list with triggers, the subtitle layer, and the cue
  map.
- `hooks/*.c`, `hooks/*.S`: the trampolines and the per-game glue, built with
  sh-elf GCC 3.4 against a small shared runtime: entry stub, patch applier,
  cache purge, VBlank chain, text drawer.

## Checking a pack without the console

`emu/mednafen` already serves sectors through our `disc.c`, so the `ENTR`,
`SECT`, `FILE` and `CUES` code runs there as-is, as long as it lives in the
files `hostify.py` copies.

The Mednafen patch maps the SAROO 8 MB CS0 window at `0x02800000` while
retaining the emulator's selected backup or expansion cart. The host fills
the window from the pack's `BLOB`, and firmware cue writes land there. The
real-disc path calls into the BIOS from the menu, which the emulator doesn't
run. That path needs hardware checks.

A pack check run:

```
./ssrun --cue x.cue --eng x.eng --out runs/x-eng --seconds 120 \
        --press 30:start --press 45:a --shot-every 2
```

followed by OCR of the screenshots (macOS Vision, through a small Swift
helper) against `script.csv`, and a log line from the stub for each patch
applied or skipped. `frames.txt` shows a hang as frozen frames, as it does
now.

## First targets

1. **Hook pipeline: OutRun (Japan).** It already boots on hardware and in
   the emulator, and it has no text to translate, which keeps this test
   about the mechanism only. The pack plants the entry patch, chains VBlank,
   and draws a test line on a free layer, then a cue-driven line when a
   CD-DA track starts. This proves pack loading, the entry patch, cache
   handling, running from CS0 under the game's ASR0 setting, and the cue
   word.
2. **Text prototype: Hissatsu Pachinko Collection Rev A.** The first
   pointer-repoint pack works in the emulator, but visible English and the
   Latin font remain to be proved. **Target game: Magic Knight Rayearth
   (Japan)** from a physical disc, with English dialogue and FMV subtitles
   supplied by a SAROO pack.

## Phases

1. **Pack loader and entry hook (images).** MCU: find and parse the `.eng`,
   load `BLOB`, patch the entry point in `disc.c`'s read path. Saturn:
   the stub and runtime. Emulator: the CS0 cart. Done when the OutRun test
   line shows in the emulator and on hardware.
2. **Subtitles.** `CUES` in the MCU, the VBlank text drawer, and subtitle
   rows in `script.csv`. Done when OutRun shows a line timed to a music
   track.
3. **First text game.** String repointing and a Latin font, then VWF if the
   renderer allows it. `trans strings`, `trans check`, and OCR checks in the
   emulator.
4. **Real discs.** The menu-driven boot with the redirected vector. Check
   the BIOS revisions on hardware. Hooks on the game's loader and play call
   for packs that need them.
5. **Later.** Importing existing fan patches (xdelta/IPS/PPF → `FILE`
   sections), more languages, and VWF as a shared library for games whose
   renderers look alike.

## Open questions

- Which pointer the BIOS boot path should redirect, for each BIOS revision
  (phase 4).
- Whether the 16 MB at `0x03000000` really decodes (the address logic only
  shows A23–A0 reaching the SDRAM).
- Whether any game the user wants clears or tests CS0 at `0x02800000`. The
  stub can check that the pack area is intact at each VBlank, and log it.
- Slave SH-2: patches to slave code need the slave's cache purged too, which
  the stub can only do once the slave is running. One option is a `load`
  patch on the code that starts the slave.
