# Translation packs for physical discs (plan, for review)

Status: proposal. Nothing here is implemented or has run on hardware. Written
2026-11-03 from a read of `saturn/menu.c`, `saturn/cdboot.c`, `saturn/savemem.c`,
`mcu/trans.c`, `mcu/main.c`, `fpga/rtl/SSMaster.v` and roo.lang's `runtime/` and
`docs/`. Code sizes are estimates.

## Goal

A pack sits at `/SAROO/TRANS/<product-id>_<version>.lang`. The user puts in the
matching disc, either at power-on or through "Boot the CD in the drive", and the
game boots with the pack applied. A disc with no matching pack boots exactly as
it does today.

## What a physical disc can and can't do

While the real drive is in use, the real CD block hands sectors to the SH-2 over
the bus. The MCU never sees them (`SS_DATA_OE` in `SSMaster.v`, and "Framing" in
`RIP_TO_SD.md`). Everything in `trans_patch_sector` and `trans_cue_play` depends
on the MCU serving the data, so none of it runs.

| Pack feature | SD image today | Physical disc |
|---|---|---|
| `BLOB` in cart RAM | MCU copies it | Same, unchanged |
| Entry jump (`ENTR`) | MCU patches the sector as served | Saturn patches RAM after the first read (phase 1) |
| `PTCH` boot hooks, VBlank hook | Pack's stub | Same, unchanged |
| Movie captions from `movie.c` hooks | Works | Should work; game hooks, no MCU part |
| `CUES` cue word | MCU writes it | Never written; the runtime shows no captions and doesn't crash |
| `FILE`/`FMAP` sectors (menus, dialogue, fonts) | MCU replaces them | **Not possible this way.** Needs phase 3 and a per-game hook in the pack |

So the firmware alone gets a pack's code running, not its replaced files. The
current Rayearth build (64 runs, 10,846 sectors) keeps Japanese text on a real
disc until phase 3 and its Rayearth hook exist. roo.lang's `docs/PROGRESS.md`
reaches the same conclusion.

## Design

### Boot

`drive_boot` in `saturn/menu.c` is the single path for both power-on and the menu
row. It gains one branch, after `cdboot_read_ip`:

1. `ss_call(MC_BOOT, BOOT_REAL_DISC | BOOT_LOADER)`, as today. This must stay
   first, because it calls `trans_reset`.
2. The menu puts the IP's 16 product/version bytes at `MSG_ADDR` and calls
   `MC_PACK_DISC`. The MCU builds the path, runs `trans_open` in a new disc mode
   (below) and copies `MTCH` and `ENTR` to `INFO_ADDR`. Reply: 1 loaded, 0 none,
   -1 from an old MCU.
3. **No pack, or any failure:** as now. A pressed disc for this console's area
   takes `handover` (SYSRES and the stock BIOS); a foreign disc or a CD-R takes
   `cdboot_boot`.
4. **Pack:** the menu compares the IP CRC of `CDBOOT_IP` with `MTCH`, before
   `area_patch` changes the IP. If it matches, it boots through the hook below
   instead of either. So this branch has to come before the `handover`, not after.

### The hook is the one saves already use

`loadcd_boot` restarts the BIOS, so no code of ours survives it (`SD_SAVES.md`).
`savemem_boot` avoids that with no per-game table, so it adds no per-game patching
to the firmware: its `read_1st` runs after the BIOS has loaded
the first-read file and before the game starts. Split it so the boot takes a list
of jobs, with emulated system memory as one and the pack as another.

After `go()` in `read_1st`, the pack job:

1. Computes the CRC32 of the first-read file in RAM, at the IP's load address, for
   `MTCH`'s byte size, and compares it. This replaces a second read from the
   drive, so it costs under a second for a 1 MB file (estimate) and no read-loop
   code. If the first read is not yet complete when `go()` returns, this step has
   to move; the Mednafen test below checks it.
2. Checks the 12 original bytes at `ENTR`'s Saturn address.
3. Writes the same jump `trans_patch_sector` writes, then purges the cache.

If anything fails, it leaves RAM alone and the game boots untranslated, with
`BLOB` inert in cart RAM. The pack's stub needs no change: it restores the 12
bytes and continues as it does on an image.

An entry outside the first-read file is refused, because that code isn't in RAM
yet. The loader's high-work-RAM rule already covers the address.

### `trans_open` in disc mode

- Skips everything that calls `disc_read`: IP and first-read CRCs, the entry
  sector, source-sector CRCs. The Saturn does the first two and the entry bytes.
- Doesn't arm `CUES`.
- Requires a new `DISC` section, otherwise the pack is rejected.
- Still validates the header and sections and copies `BLOB`.

### The `DISC` section marks a pack as written for this

The runtime of an image-only pack may assume replaced data, such as a moved glyph
table, so hooks without the data could crash the game. Only a pack that declares
itself is applied to a disc.

| Section | Payload |
|---|---|
| `DISC` (optional, 4 bytes) | u32 offset within `BLOB` of a mode word. The MCU writes 1 there on a disc boot; the builder leaves it 0 |

The loader ignores unknown sections, so these packs still load on old firmware
and on images. The runtime reads the word to skip what can't work on a disc.
A pack without `DISC` logs `trans: <path> is image-only`, and the disc boots
without it.

### Which pack, and turning it off

`/SAROO/TRANS/<product-id>_<version>.lang` first. Then `pack_disc` looks for the `.lang` beside
each image in the game list, scanning the card first if the menu hasn't yet, and takes the
first whose `MTCH` product and version match and that has `DISC`. A `none` line in
`/SAROO/trans.txt` for that image skips its pack, so the Z picker's None also turns it off
for the disc. A pack in `/SAROO/TRANS/` is turned off by renaming it. There's no
`trans.txt` key for a disc with no image, no picker, and no scan of `/SAROO/TRANS/` by
contents; `mcuapp.bin` has no room for them.

### What the user sees

The menu shows no separate pack message; a disc with no pack now waits for the lookup too,
time not yet measured. Failures don't block the boot. `event ff23` in `fw_bootlog.txt` already reports
the pack state. A trace step records which branch ran.

## Replaced files on a disc (phase 3)

The MCU keeps the pack open with its checked run table, as it does for images. A
new command serves one replaced sector to the Saturn:

| Command | Argument | Does |
|---|---|---|
| `MC_PACK_SECT` | FAD | If replaced, copies 2048 bytes to a window in cart SDRAM and answers 1; otherwise 0 |

The pack hooks its game's file loader and, after each load, overwrites the
buffer sector by sector. The firmware stays game-independent; the hook address
and its logic live in the pack, which `README.md` already allows.

This is the part with the most unknowns:

- Loads block on an SD read per replaced sector. A hook on a streaming path could
  disturb voice or movie playback.
- Source-sector CRCs can't be checked, so a wrong sector is only ruled out by the
  disc's identity. The replacement CRCs are still checked at load.
- Rayearth's loader has to be found, and `load`-triggered patches aren't in
  `runtime/` yet.
- Preloading into cart RAM is simpler but doesn't fit: 10,846 sectors are 21 MB
  against `PACK_MAX`'s 8 MiB. It could suit a small pack, such as the five message
  files at 156 sectors.

The user ran `menu-v4` plus `DISC` from the SD image on a console on 2026-11-04 and it worked,
so the English artwork and the pack hold up on hardware.

`0RALLY.DAT` turned out to need no code hook. The source pointers for the three blocks are
in a static table inside the first-read file, so `menu-disc-v1` (roo.lang,
`games/sega-rally/tools/build_disc.py`) changes five pointers from its stub and carries the
blocks in `BLOB`: 11,924 bytes, no `FILE`, and no MCU change. The game adds `0xfde40200` to
each pointer at run time, so the table stores `BLOB` address minus that. In Mednafen with the
original image and no replaced sectors, SELECT GAME shows the English under `--cart auto`,
`none` and `ram4`. On a console from the physical disc, 2026-11-04, the user reports English on
SELECT GAME. That is the first English from a disc. The details are in roo.lang's
`games/sega-rally/HANDOFF.md`.

The v6 pack adds the no-save warning and the 80-block notice from `BACKUP.DAT`. That block is a
sixth pointer of the same kind: `0x060303d0` holds `0x02882000`, and the game adds `0xfd97e000`.

The best first target is Sega Rally, not Rayearth. Its `menu-v4` pack replaces 8
sectors of `SCRL_SLT.DAT` (16 KB), which fits in `BLOB`, so that test needs no
`MC_PACK_SECT` and no SD reads during play. It still needs a pack hook that overwrites
the file in RAM after the game loads it and before it decompresses the tiles. That
hook point hasn't been found.

### Rejected

- **FPGA substitution on the data port.** It would have to track CD-block commands
  and answer inside a bus cycle, with FPGA risk (item 9 corrupted SDRAM).
- **SH-2 User Break Controller on the CD registers.** It doesn't see where the
  data lands or SCU DMA, and games may use it.
- **Saturn-side CD-block emulation.** No hook on a game's direct register access.

Ripping the disc (`RIP_TO_SD.md`) is the other way to get a whole translation from
owned media, with every feature working. It was abandoned: the console can't read
a disc's audio tracks.

## Memory and sizes

- `mcuapp.bin` in the current build is 65,304 of 65,536 bytes, **232 free**. Phase 2
  is estimated at 150-300 bytes and phase 3 at about 100. It may not fit. The
  build may also carry the uncommitted `firmware/mcu/Makefile` change; measure a
  clean one first.
- Saves keep priority. The first thing to cut is `MC_DIAG` and any other rip-only
  code, then the `MC_TPICK` paths if needed.
- `ssfirm` gains one branch, a CRC and the hook job, with its limit to check in
  `saturn/ldscript`.
- No FPGA change. `CS0_RAM4M`, which real discs already use, maps `0x02800000`
  according to `SSMaster.v`. No hardware test has confirmed that with a real-disc
  game running.

## Risks

- **`savemem_boot` has never run against the real CD block.** It has only booted
  through our emulated one. Phase 0 settles this first; if it fails, nothing later
  matters and the next candidates are in roo.lang's Phase 4 checklist.
- **BIOS 1.03** is refused by `savemem_supported`. On that BIOS the disc boots
  without the pack, and the log says so. BIOS 1.00 is unchecked.
- **This boot skips the BIOS's checks.** The menu's `cdboot_area_ok` result has to
  stay in force for a foreign disc.
- **A-bus timing.** `read_1st` keeps its timing fix because the pack runs from the
  cart. On an image this is proven; on a disc it's part of phase 1.
- **Mailbox during a game** with the real drive selected is untested; phase 3
  depends on it. `SS_CMD` decodes independently of `SAROO_EN` in `SSMaster.v`, but
  that is from the RTL, not a measurement.
- **Multi-disc games.** The check runs at boot only. A swap keeps the hooks loaded,
  so a pack has to handle that itself.
- **Reset.** Confirm the MCU's reset path clears the pack, as `MC_HELLO` does for
  images, so the next no-pack boot is clean.

## Phasing

Each phase can stop there and leave a working firmware.

0. **Go or no-go, on hardware.** A test build that takes `savemem_boot` with no
   pack on a real disc. OutRun (JP) and Rayearth (JP) reach gameplay, and the audio
   and movies match a normal boot. No MCU change.
1. **Saturn hook.** Split the boot jobs and add the pack job, with a fixed test blob.
   Test in Mednafen with `--backend stock --cart ar4mp --cart-rom`, as
   `cdboot_test` does. `ssrun` maps the `0x02800000` window only for the `saroo`
   backend, so it needs a small change. Then on hardware.
2. **End to end.** `MC_PACK_DISC`, disc mode, the `trans.txt` key, the `DISC`
   section, and `tools/trans build` support in roo.lang. Done: Sega Rally's pack loaded
   from a physical disc on a console. **This is the first release.**
3. **Replaced files.** A loader hook in Sega Rally's pack, with its 8 sectors in `BLOB`.
   `MC_PACK_SECT` waits for a pack too big for that.

## Phase 0: the test build

`make -C firmware/saturn probe` builds `ssfirm_probe.bin` beside the normal
firmware. With `-DBOOT_PROBE`, `drive_boot` boots a real disc through
`savemem_boot` with the backup-library hook left out, and with no pack. A BIOS the
hook doesn't support (`savemem_supported`) boots as normal. The normal build's
`menu.o` and `savemem.o` disassemble identically to before the change. No MCU change.

On a console:

1. Keep a copy of `/SAROO/ssfirm.bin`, then copy `ssfirm_probe.bin` over it, named
   `ssfirm.bin`.
2. Power on with the disc in the drive, or use "Boot the CD in the drive". Autostart
   skips the disc check on power-on, so use the row if it's on.
3. Compare with a normal boot: boot, attract, a race, the music, movies.
4. Press **Reset**, not power: the record lives in cart SDRAM. The menu shows a
   `probe:` line for 6 s and appends it to `/SAROO/fw_bootlog.txt`.
5. Put the saved `ssfirm.bin` back when done.

| `probe:` field | Pass | Means otherwise |
|---|---|---|
| `stages` | `07` or `0f` | Bits: 01 boot started, 02 hook entered, 04 first read returned, 08 `clock_done` ran, 10 the boot returned with an error |
| `load` | `06004000` on Sega Rally | The IP's first-read address |
| `crc240208` | `087e094f` on Sega Rally | The first-read file isn't whole in RAM when the hook runs, so the pack job has to move |
| `crc64k` | `4295bc98` on Sega Rally | The first 64 KB differ |
| `ret` | 0 | The BIOS's error code from the boot |

No `probe:` line means the hook path didn't run. Boot-log event 21 step 5 then says
which path did: 3 normal, 4 hook.

On a console, 2026-11-03, Sega Rally (Japan) disc, JP console, card `mcuapp.bin` dated
19:13: `fw_bootlog.txt` has event ff20 `0003`, step `5004` and
`probe: stages 0f load 06004000 crc64k 4295bc98 crc240208 087e094f ret 0`. All of it
passes. The run stayed up about 225 s until Reset, and the user reports it played
normally, including attract mode, a race and music. The line did not show on screen,
cause not established; the log is the record. Rayearth has not run on a console.

In Mednafen's own CD block (`test/probe_test.c`), not a console and not the menu:

| Disc | Result |
|---|---|
| Sega Rally (Japan) | CRC `087e094f`, as expected. Frame hashes match a normal boot at every sample to 60 s |
| Rayearth (USA), Rayearth (Japan, 4M) | Reach the intro movie. Frame hashes differ from a normal boot, cause not established; no difference in behaviour was looked for beyond the screenshots |

In the emulator the record, in low work RAM, lost bit 01 and the magic during the
boot, apparently because the BIOS clears that memory. Cart SDRAM on a console should
keep them. The menu's `probe:` report has not run anywhere yet.

## Phase 1: the pack job

`savemem_boot` is now `hook_boot(bup, pack)`, with `savemem_boot` a wrapper that asks
for the system-memory job alone. `pack_apply` in `saturn/savemem.c` is the pack job from
"The hook" above, and goes in every build. There's still no MCU part: in the probe build
`probe_pack` recognises Sega Rally's product, version and IP CRC, copies
`saturn/packstub.S` to `0x02800000` from the Saturn side, and passes Rally's `MTCH` and
`ENTR` values. Any other disc boots as in phase 0. The stub leaves a marker, then does
what roo.lang's `entry.S` does.

On a console, the same steps as phase 0, with Sega Rally. `fw_bootlog.txt` should have
step `5005` and:

```
probe: stages 0f load 06004000 crc64k 4295bc98 crc240208 087e094f ret 0 pack 00 stub 53545542
```

| Reading | Means |
|---|---|
| `pack 00`, `stub 53545542` | Passed: the jump went in, the stub ran from cart RAM, and the game continued |
| `pack 00`, `stub 00000000`, game hung | The jump went in but the stub didn't run, so look at `0x02800000` under `CS0_RAM4M` or the A-bus timing |
| `pack 02` or `03` | Refused on the file CRC or entry bytes; the game boots unpatched |
| Step `5004`, `pack ff` | `probe_pack` declined: the disc isn't this one, or cart RAM didn't hold the stub |

Results in Mednafen's own CD block, with the stub and record in the Action Replay's RAM:

| Build | `pack` | `stub` | Entry bytes at 60 s | Game |
|---|---|---|---|---|
| `probe_test0`, good | 00 | `53545542` | Restored | Reaches attract |
| `probe_test1`, wrong file CRC | 02 | 0 | Untouched | Same frames as `probe_test0` |
| `probe_test2`, wrong entry bytes | 03 | 0 | Untouched | Same frames as `probe_test0` |

All three differ in frame hashes from a plain `cdboot_test` boot from 25 s on, by the same
amount. The rejected runs do too, so that isn't the stub; the cause isn't established.
`bupboot_hook` still installs the system-memory job (vector `020017d8`, card formatted).
The normal `menu.o` disassembles as before. `fwtest.py` wasn't run; the MCU didn't change.

On a console, 2026-11-04, Sega Rally (Japan) disc: step `5005` and
`probe: stages 0f load 06004000 crc64k 4295bc98 crc240208 087e094f ret 0 pack 00 stub 53545542`.
All of it passes: the menu's path ran, the Saturn wrote the stub to `0x02800000`, the jump
went in, the stub ran from cart RAM, and the game ran about 170 s until Reset. How it played
compared with a normal boot wasn't checked on this run. The refusal cases have only run in
Mednafen.

## Phase 2: real packs

`MC_PACK_DISC` (0x0115) and `trans_load_disc` in `mcu/trans.c` do the lookup above and copy
`BLOB`, then leave no pack active. `disc_pack` in `saturn/menu.c` checks the IP CRC and builds
the job; it's in the normal build. In the probe build a disc with no pack still takes the
hook boot; the normal build sends it to the reset as before. `packstub.S` and `probe_pack`
moved to `saturn/test/`. `tools/trans add-disc` in roo.lang adds `DISC` to an existing pack,
and the manifest key is `disc_word_offset`. A `DISC` value of 0xffffffff means no mode word.

`mcuapp.bin` is 65,524 of 65,536 bytes: **12 free**. To fit, five UART lines went:
`menu: rom`, `ssfirm.bin:`, `menu: %d games`, `trans: picker for`, `trans: FILE replaced`.

`fwtest.py`: 352 checks pass, including the `MC_PACK_DISC` section. Two older checks needed
changes: the update test's 16-byte append no longer fits, and its unknown command was 0x0115.

On a console, 2026-11-04, Sega Rally (Japan) disc, with `menu-v4` plus `DISC` beside the
card's image and no `/SAROO/TRANS/` folder: step `5005` and
`probe: stages 0f load 06004000 crc64k 4295bc98 crc240208 087e094f ret 0 pack 00 stub 00000000`.
The lookup found the pack, the MCU loaded it, the IP CRC matched and the jump went in. This
pack's stub leaves no marker, so `stub 0` is expected. The run lasted about 48 s until Reset.
The lookup's time isn't in the log, because the log restarts at `MC_BOOT`. The game reached
attract with no noticeable delay (user report), which also shows the stub ran.

The user doesn't own Rayearth on disc, so the captions test can't run on it. Phase 2 stops at
this result, with no visible English from a disc yet. Sega Rally in phase 3 is the first
test that can show any.

## Testing

1. **`fwtest.py`.** Disc mode: matching ID, no file, no `DISC` section, a damaged
   pack, `none`, a named pack, a missing named pack. An old MCU's -1. Built with
   `make_pack` in `emu/mkfwdisc.py`.
2. **Regression.** A no-pack real disc takes today's code path in every case. Image
   packs are unchanged in `fwtest` and the Mednafen batch.
3. **Mednafen.** A wrong first-read CRC, wrong entry bytes and a correct pack. It
   can't check the real drive or menu handover (roo.lang `PROGRESS.md`, Phase 4).
4. **Hardware.** The phase 0 and phase 2 runs above, a disc with no pack, a pack for
   another version of the same game, Reset then a different disc, and an audio CD.

## Who builds what

Boot-path changes stay with the main model. Mechanical work goes to lower ones,
and any subagent is told about the no-commits window.

| Work | Model |
|---|---|
| `savemem_boot` split, hook job, `trans_open` disc mode | Opus |
| `fwtest.py` and `mkfwdisc.py` cases, `ssrun` window, `MC_PACK_DISC` plumbing | Sonnet |
| `tools/trans` `DISC` section, doc updates | Sonnet |
| Size checks, log reading, Mednafen batches | Haiku |

## Open questions

- Does phase 3 belong in this firmware update, or does the first release stop at
  code hooks and captions? Rayearth's menus and dialogue stay Japanese on a disc
  without it.
- Is the opt-out through `trans.txt` enough, or should a held button at boot skip
  the pack? A button costs little and needs no card edit.
- What is the CD block's periodic status report worth as a cue source? From memory
  it carries the current FAD, so the runtime could poll it in VBlank in place of the
  MCU's cue word, with no per-game hook. Check it against the manual, then on
  hardware.
