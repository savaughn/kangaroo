# How Rayearth subtitles appear over the Japanese movie

This describes the **SD image** path tested with *Magic Knight Rayearth*
(Japan), `GS-9018 V1.007`, 4M Redump revision. The Japanese Cinepak movie
and audio remain in the disc image. The `.eng` pack supplies code, a font,
cue data, and text; it does not replace or re-encode the video.

```text
script.csv + manifest.toml + SH-2 runtime
                 | trans build
                 v
    Magic Knight Rayearth (Japan) (4M).eng
                 | MCU loads and validates at boot
                 v
  8 MB SAROO CS0 RAM at Saturn 0x02800000
                 | entry stub chains VBlank
                 v
  VBlank picks a timed row and writes glyphs to VDP2 NBG0
                 |
                 v
     Saturn composites text above the VDP1 movie
```

## Boot and cue

1. `trans build` reads the cue image and the Rayearth ISO directory. The
   `cue_files = "CINEPAK/GAME_*.CPK"` rule in `manifest.toml` assigns 42
   file cues, sorted by name. `GAME_00.CPK` is cue 1; its first sector is
   FAD 93847 in this disc revision.
2. When the menu boots that SD image, `firmware/mcu/main.c` asks
   `firmware/mcu/trans.c` to load the `.eng` file next to the `.cue`. The
   loader checks product/version, the IP sectors, the first-read file,
   the original entry bytes, and the pack layout. It copies the runtime
   BLOB into SAROO CS0 RAM (Saturn `0x02800000`; MCU `0x61800000`). An
   absent or mismatched pack leaves the image boot unpatched.
3. As the MCU serves the game's first-read sector, it replaces 12 entry
   bytes with a jump to the pack. The SH-2 stub restores those bytes,
   applies checked RAM patches if present, installs a VBlank handler,
   purges its cache, and resumes the game's original entry point. The
   VBlank handler calls the subtitle tick, then chains to the game's
   prior handler.
4. When the MCU serves the first sector of `GAME_00.CPK`, it writes cue
   ID 1 and resets the cue frame counter in the pack RAM. The SH-2 reads
   that word through its cache-through alias at `0x22800000` and advances
   the counter once per VBlank. The emulator saw cue 1 arm at 17.171 s;
   hardware boot time may differ.

## Choosing and drawing a line

`script.csv` rows have `cue`, `start`, `end`, and `english` fields. The
builder stores each subtitle as a 76-byte record: big-endian cue ID,
start/end VBlank frames, and 64 bytes of zero-terminated ASCII. A `|` in
the text starts a second line. The current draft has 16 rows for cue 1,
covering frames 0–5500. The wording and timing are provisional.

On each VBlank, `current_subtitle()` selects the first row whose cue ID
matches and whose frame lies in `[start, end)`. The drawer updates pixels
only when the selected row changes. It clears a rectangle when a line
ends. Glyphs come from `firmware/saturn/font_latin.h`; each foreground
pixel gets a black shadow pixel one row and column below it.

## Why the text sits above the movie

Rayearth displays the Cinepak movie through VDP1. The subtitle runtime
uses a separate VDP2 NBG0 **256-color bitmap** in VRAM B1 at
`0x25e60000`. Palette index 0 is transparent, index 1 is white text,
and index 2 is the black shadow. The text starts at screen position
`(56, 190)`; a second line starts 16 pixels lower.

The palette format changes between playbacks: the initial opening uses
RAMCTL color mode 2 (RGB888, two words per color), while title-screen
replays use mode 0 (RGB555, one word per color). The drawer reads RAMCTL
and writes white and black in the current format each time a subtitle is
displayed, without changing the game's global color mode. Writing RGB888
values during an RGB555 replay caused black text with a red shadow.
`python3 tests/translation/test_overlay.py` checks mode changes across
replays, including mode 1's RGB555 format, and same-line palette recovery.
The mode selection is documented in Sega's
[VDP2 manual](https://www.infochunk.com/saturn/segahtml_en/hard/vdp2/hon/p15_20.htm).
The user confirmed the replay color fix on a physical Saturn on 2026-11-01.

The runtime sets NBG0 priority to 7 and VDP1 sprite priorities to 6, so
VDP2 composites the letters in front of the movie. Rayearth leaves VRAM B
unsplit (`RAMCTL=0x2000`), so its B0 cycle table controls access to the B1
bitmap; the runtime sets that table to `0x4444`. It enables NBG0 only
while a subtitle is selected. No subtitle pixels are burned into the CPK
file.

## Verification and current limits

In Mednafen, the pack passed `trans check`, and the Japanese movie showed
English lines at 20, 45, 75, and 105 seconds. Cropped and enlarged
screenshots also yielded the expected lines through OCR, apart from minor
glyph recognition errors. On 2026-10-31, the same SD image and pack
rendered subtitles on a physical Saturn.

That Saturn test also found a repeated audio stutter of roughly half a
second every couple of seconds. With the `.eng` file renamed, the same
firmware and SD image play without that stutter. The cause within the
pack is **not yet established**. The renderer writes VDP2 registers on
active VBlanks and clears/draws bitmap pixels when the selected line
changes; the MCU also serves the CPK data. The next controlled test is
an otherwise identical pack with `overlay_test = false`, which retains
the entry/VBlank hook and movie cue but disables the VDP2 drawing. A
30-second emulator run confirmed that this diagnostic pack boots, arms
cue 1, counts VBlanks, and shows no subtitles. On a physical Saturn the
audio still stuttered with this variant, so pixel drawing alone does not
explain it. A hook-only pack without CUES also stuttered; a pack that kept
the entry patch and CUES but skipped VBlank installation played cleanly.
The VBlank path is therefore implicated. A wrapper whose tick immediately
returns played with clean audio, narrowing the stutter to the tick's work.
The per-VBlank debug counter, VDP2 BGON read, and status/seen writes have
been removed, but a cue-only pack and a read-only cue pack still stuttered
on a fixed MCU build. See [AUDIO_STUTTER_HANDOFF.md](AUDIO_STUTTER_HANDOFF.md)
for the controlled result matrix and next test. The physical-disc boot
path is separate and remains disabled.

Implementation: `tools/trans/trans`, `firmware/mcu/trans.c`,
`tools/trans/runtime/entry.S`, and `tools/trans/runtime/vblank.c`.
