# Translation work

Target: **Magic Knight Rayearth (Japan), played from a real disc with an
English `.eng` pack on SAROO**. The image path is a development route. The
real-disc path must overlay dialogue and FMV subtitles from Saturn code,
because the MCU cannot replace sectors served by the physical CD block.
The Japanese and US Redump images were located in the user's Saturn archive
on 2026-10-31. The Japanese `GS-9018 V1.007` 4M image is now available for
emulator analysis; physical-disc behavior still requires a Saturn test.

## Phase 1 — image loader and entry hook

- Implemented: version-1 SRTR `MTCH`/`BLOB`/`ENTR` loader in `mcu/trans.c`;
  matching uses the IP identity plus CRC32 of FAD 150–165 and the first-read
  file. `BLOB` copies to MCU `0x61800000` (Saturn `0x02800000`). The entry
  sector is changed only when its original 12 bytes match. An absent or
  mismatched pack leaves the read data unmodified.
- Implemented: `tools/trans/trans build`, `check`, `dump`; SH-2 entry stub
  built with GCC 3.4, restores the 12 bytes, applies boot `PTCH` records
  with original-byte checks, purges the master cache and returns. Mednafen
  has a `saroo` cart with 8 MB at `0x02800000`, and `ssrun --eng` loads a
  specified pack.
- Verified: OutRun (JP) pack passes `trans check`; emulator logs the entry
  sector patch and the Saturn stub marker, then advances to the title and
  gameplay. After mapping the CS0 window alongside the normal auto cart,
  12-second no-pack and intentionally mismatched-pack runs both have
  byte-identical `cdb.log` and `frames.txt` to the earlier no-pack baseline
  (`/tmp/outrun-plain`). The Mednafen patch dry-runs against pristine 1.32.1.
- After the 2026-10-31 CD timing changes, the 12-second no-pack and packed
  OutRun runs still match each other in both files. Their frames match the
  old baseline; the new CD log timestamps differ from the old baseline as
  expected from the drive change. A 25-second packed run still logs the
  stub and 561 VBlank calls.
- Implemented and verified the VBlank-out vector chain; the OutRun emulator
  counted 562 calls by 25 s and continued to gameplay. A test NBG3 drawer
  was tried on two VRAM banks. It obscured OutRun's loading and title text,
  so the renderer was removed from the active runtime.
- **OutRun acceptance still blocked:** no visible test line on an OutRun-free
  layer and no Saturn hardware check. The Rayearth-specific NBG0 bitmap
  overlay now displays text over its FMV in the emulator. Slave SH-2 cache
  purge is not implemented for future slave patches.

## Phase 2 — subtitles

- Implemented: `CUES` FAD ranges in the pack, MCU play-start matching,
  and an 8-byte cue word in the BLOB (cue ID and frame counter reset). OutRun
  test row is in `tools/trans/examples/outrun/script.csv`.
- Verified: OutRun's first music track is requested from FAD 1501, its
  stored pregap. With the corrected range the 70-second emulator run logs
  `trans: cue 1 at FAD 1501` at emulated time 63.452 s.
- The VBlank runtime increments the cue frame word once a cue is active.
- Implemented a Latin-font NBG0 bitmap drawer for Rayearth's JP FMV.
  `cue_files = "CINEPAK/GAME_*.CPK"` builds 42 movie cues; the MCU arms each
  on its first served data sector. Subtitle rows in `script.csv` compile to
  a table in the BLOB, keyed by cue ID and elapsed VBlank frames.
- Verified: GAME_00 first-sector FAD 93847 arms cue 1 at 17.171 s. The
  draft English song captions render as two lines over the Japanese FMV
  at 20, 45, 75, and 105 s in a 110 s emulator run. The 16 rows cover
  cue frames 0–5500. They are original paraphrases, with estimated timing,
  and need a listening pass against the Japanese audio. No-pack `cdb.log`
  and `frames.txt` remain byte-identical to the pre-drawer no-pack run.
- Cropping the subtitle area, isolating white glyphs and enlarging it for
  Tesseract recovered the expected English lines at 20, 45, 75 and 105 s
  (with minor `I`/`|` OCR errors). Full-frame OCR at native resolution is
  unreliable because the captions are small against the video.
- The pack builder now reserves the runtime's `.bss` before appending cue
  and subtitle data. Before that fix, the cue frame overlapped a renderer
  pointer; after it, the 30 s run reads cue 1 at frame 766.
- **Remaining:** finalize the English wording and timing against the Japanese
  song, check layer management across every FMV and gameplay scene, and the
  physical-disc boot path.
- Physical Saturn test on 2026-10-31: the SD-image pack rendered subtitles
  over the Japanese opening movie. Audio repeated about half a second every
  couple of seconds during the test. On 2026-11-01, the same firmware and
  SD image played without stutter when `.eng` was renamed. The pack is
  implicated; its exact mechanism is unknown. An overlay-disabled pack
  (same entry hook and movie cues) built and passed `trans check`; a 30 s
  emulator run showed cue 1 and VBlank activity but no subtitles. It is
  ready for the next physical Saturn comparison. The
  rendering path is documented in
  `tools/trans/examples/rayearth/RENDERING.md`.
- The card was remounted with a newer MCU app (49,276 bytes, matching the
  current local build; the earlier test used 48,412 bytes). The next Saturn
  run uses the overlay-disabled pack, but a clean result must be followed
  by reproducing the full pack on this same MCU build before attributing
  the stutter to drawing.
- Physical Saturn test with `overlay_test = false`: the stutter persisted
  despite no subtitle drawing. The MCU cue and VBlank frame tick still ran.
  A second pack removed CUES and subtitle rows while retaining the
  entry/VBlank hook; stutter persisted and was possibly worse. These runs
  used the newer 49,276-byte MCU app, so the next necessary control is a
  no-pack run on that same MCU build. Only if that baseline is clean can
  a no-VBlank pack usefully isolate the interrupt hook.
- The no-pack run on the same 49,276-byte MCU app was clean. This confirms
  the current pack-dependent stutter. The next hardware pack keeps the
  entry patch and MCU movie cues but omits `vblank_install()`; it built,
  passed `trans check`, and booted the FMV in Mednafen.
- Physical Saturn test with that no-VBlank-install pack had clean audio.
  This isolates the stutter to the installed VBlank path. A pack with the
  VBlank wrapper and original-handler chain intact, but a two-instruction
  no-op tick, is now staged for hardware. It boots the FMV in Mednafen;
  the hard-coded host debug offsets shifted in this diagnostic build, so
  its end-of-run counter values are not meaningful.
- The no-op-tick wrapper also played with clean audio on the physical
  Saturn. The stutter therefore requires work inside `vblank_tick()`, not
  merely replacing the vector or chaining the game's handler. Removed
  per-VBlank diagnostics (counter, VDP2 BGON read, status/seen stores)
  while preserving cue-frame advancement and rendering. The revised full
  pack passed `trans check`, showed captions at 20, 45, 75 and 105 s in
  Mednafen, and is staged on the SD card for hardware audio validation.
- The revised full pack still stuttered in the next Saturn report, but the
  MCU app on the card had been intentionally updated from 49,276 to
  51,448 bytes during the test series. Comparisons across those builds
  cannot isolate the pack operation. The 51,448-byte build is now held
  fixed; the pack was temporarily disabled for a new no-pack baseline,
  followed by cue-only and full-pack comparisons.
- On the fixed 51,448-byte MCU build, the no-pack baseline was clean but a
  cleaned cue-only pack (overlay disabled; VBlank reads cue ID/frame and
  writes the incremented frame through cache-through CS0) still stuttered.
  A read-only cue diagnostic pack performed the same cue reads without
  the per-frame write; audio still stuttered. The write is therefore not
  necessary for the fault. A detailed test matrix, build hashes, card
  state, and next discriminator are in
  `tools/trans/examples/rayearth/AUDIO_STUTTER_HANDOFF.md`.

## Phase 3 — first text game

- Surveyed with `trans dump`: Amagi Shien has separate `FONT.BIN` and
  `KANJI.BIN` but no clear text in its first-read binary. Hissatsu Pachinko
  Collection Rev A has a dedicated `DATA/FONT.BIN` and readable Shift-JIS
  dialogue and menu strings in `A00.BIN`; Galaxy Fight is a fighting game
  with a much larger asset tree. **Hissatsu is the practical text prototype.**
- Implemented `trans strings --at FILE:offset` and `--scan FILE`; the latter
  found Hissatsu's `パチンコをする` at `A00.BIN:0x36f50` and a pointer at
  `A00.BIN:0x2abac`. Its example pack repoints that RAM pointer to
  `PLAY PACHINKO` in CS0. The emulator reports `PTCH applied=1 skipped=0`.
- **Acceptance still blocked:** the translated string has not been seen on
  screen. The 90-second emulator run stayed in the title sequence under the
  test inputs. A Latin font, renderer inspection, and OCR check remain.
  Hissatsu is a prototype; Rayearth is the intended full translation.
- Added `tools/trans/ocr`, a Tesseract screenshot check with `--expect` for
  English text. The tool runs on emulator PNGs; no translated line has yet
  reached a screenshot for an acceptance check.
- Rayearth JP and US have parallel ISO trees, including `CLEFMES.BIN`,
  `HINTMES.BIN`, `ITEMMES.BIN`, `WINMSG.BIN`, and 42 numbered Cinepak files.
  The US `WINMSG.BIN` contains readable English lines such as “Fire Arrow”
  and “Piercing flames.” The JP and US file sizes and table offsets differ,
  so copying US sectors directly is not a valid general translation method.
- Added `rayearth_messages.py` to pair the two releases' message records by
  index. It extracts 138 `WINMSG.BIN` records, 84 `HINTMES.BIN` records, 19
  `ITEMMES.BIN` records and 91 `ADV/INITMES.BIN` records. JP strings are
  glyph codes, not Shift-JIS; the US records contain readable ASCII and
  control bytes. `CLEFMES.BIN` has 109 JP versus 110 US entries and needs
  manual alignment.
- Built and checked a Rayearth JP pack (`GS-9018 V1.007`, IP CRC
  `552e82ae`, first-read FAD 313, CRC `1b49ec6a`). Its entry hook and
  VBlank chain run in the emulator. Rayearth's FMV uses VDP1 sprites above
  the default VDP2 priority; setting the NBG0 subtitle layer to priority 7
  and VDP1 sprite priorities to 6 makes the text visible. Its VRAM-B is
  unsplit (`RAMCTL=0x2000`), so the B0 cycle table controls the B1 bitmap.
  VDP2's BGON register reads back as zero in Mednafen even after a write;
  the renderer state and screenshot establish that the overlay was enabled.
- The user clarified that the US FMV has an English song rather than English
  subtitles, while the JP FMV has the Japanese song. The target is therefore
  timed English subtitle overlays over JP playback, preserving JP audio.

## Phase 4 — real discs

- **Not enabled.** The menu's "Boot the CD in the drive" entry
  (`saturn/cdboot.c`, see `firmware/README.md`) boots the disc through the
  BIOS's own loader, with no translation pack in that path. A translation
  path needs a separate menu option and
  must keep the physical CD block active while the MCU loads a product and
  version matched pack from `/SAROO/TRANS/`.
- **Blocker:** the development setup still lacks a Saturn hardware session
  with Rayearth's JP physical disc. The emulator cannot run the menu handover
  to the real CD block, so the BIOS vector, physical-disc identity read and
  play-call hooks cannot be validated here. No real-disc translation path
  has been enabled on the shipping menu.
- Hardware checks required before enabling it:
  1. On each supported BIOS revision, record the words at `0x06001340`,
     `0x0600134c`, and `0x060013d8`; confirm the branch used by the
     original SAROO `game_load.c` and identify the last callback before the
     BIOS jumps into the first-read file.
  2. Prove that redirecting that callback survives the menu-to-BIOS call
     **without SYSRES**, and that the pack stub runs with valid registers,
     stack, VBR and CD block state. Test no-pack boot first for equivalence.
  3. Check Rayearth's product/version and IP CRC on physical media. Locate
     its text lookup, font load, overlay loader and FMV/CD play entry points;
     record original bytes for each hook on the actual disc revision.
  4. Verify the free CS0 window under Rayearth's ASR0 setting, the chosen
     VDP2 layer or VDP1 fallback during gameplay and FMV, and the subtitle
     timing against physical playback. Confirm both master and slave cache
     behavior if either CPU executes patched code.

## Phase 5 — import and shared runtime

- Implemented `FILE` sector replacements in the MCU image serve path, with
  original-sector CRC preflight and replacement CRC checks. `trans import-ips`
  converts a length-preserving IPS patch for one ISO file into FILE records.
  A synthetic change to OutRun's `AGESLOGO.BG` passed `trans check`; the
  emulator logged replacement of FAD 565 and continued to the title.
- **Remaining:** xdelta and PPF import, multiple languages, and shared VWF.
  The current importer deliberately rejects patches that change file size
  or touch the ENTR sector. No xdelta3 or PPF importer is installed locally,
  and there is no source-matched Rayearth fan patch to validate conversion.
  A shared VWF needs at least two confirmed compatible text renderers; none
  are confirmed yet.
