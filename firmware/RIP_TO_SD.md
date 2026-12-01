# Rip a disc to the SD card (abandoned)

**Abandoned 2026-11-09.** The Saturn's CD block does not hand audio sectors to the
host, so a rip made on the console has silent audio tracks. A ripper that can't copy
CD audio isn't worth having, and the code was removed: `firmware/ripper/`, the
`MC_FILE_*` commands and the CD tab's copy row. Drive diagnostics, the plan's
measuring step on the Start page, went too (it freed about 13 KB of the menu). The
plan below is kept as a record.

## What ran on a console

A first build (ripper v0.1 to v0.9, never committed) ran on a console with Sega
Rally Championship (17 tracks, 195,987 sectors).

- **Data ripping worked.** 12,608 data sectors matched a reference image, written
  through the mailbox at 2x while the ripper ran as a game.
- **Audio never reaches the buffer.** An audio test played track 2 with ten settings
  (four sector lengths, two filter modes, a second filter, two play modes, Play by
  track number). Each time the drive played (status 03, the position moving) and
  the result was 0 sectors, 200 free buffers, CSCT never raised. The control, the
  data track, gave 150 sectors.
- **No hidden command.** Every command code missing from Sega's documents was sent
  with zero parameters: 160 rejected. Code `ff` got an answer that was not a
  rejection and is unexplained. A command that needs particular parameters would
  not be found this way; ruling that out needs the CD block's ROM.
- Mednafen's CD block and Yabause's hardware-level one model the same: audio goes
  from the drive to the SCSP and nowhere else.
- Capturing the audio through the SCSP's DSP was not researched.

## What the console taught, for other work on the real drive

- After `CDON` the CD block's registers hold "CDBLOCK" (`CR2-4` = `4442 4c4f 434b`,
  which reads as BUSY) and with a disc in they stay that way until the host sends a
  command. `cdboot_drive_status` now sends one.
- The CD block releases no data sector of a disc it has not authenticated, and
  `CDON` clears the authentication.
- Data sectors arrive with their 12 sync bytes as zeros.
- The last sectors of a data track before an audio track could not be read (33 on
  this disc).
- A burst of back-to-back writes to cart SDRAM from the Saturn while the MCU wrote a
  file from SDRAM ended in a FatFs disk error. It stopped when the Saturn waited for
  each write, or with a longer `sem_diskio` wait in `disk_write`; both changed at
  once, so which one mattered is unknown.

## The plan, as it was

The earlier version of this plan put the ripper in the menu. It is replaced: the
menu would have to give up its free space, and every ripper change would mean a
new `ssfirm`.

## Framing

The ripper is a small homebrew Saturn program on a disc image, in
`/SAROO/ISO/Disc Ripper/`. It appears in the game list and boots like any game,
through the emulated CD block. Then it switches to the Saturn's real drive and
copies the disc in it to the SD card, as an ordinary `.cue` + `.bin` pair that
plays through the same code path and can be copied to a PC.

The cart can't do this alone. While the real drive is in use, the FPGA hands the
bus back to the real CD block, so the cart never sees the disc's data
("Boot the CD in the drive" in `firmware/README.md`). The Saturn has to read the
sectors and the MCU has to store them, because only the MCU reaches the SD card.

## Flow

1. The menu mounts the ripper's image and the BIOS boots it. Nothing new is
   needed in the menu.
2. The program sets `SS_CTRL = CS0_RAM4M`, as `menu.c` does at start-up: `SAROO_EN`
   clear for the real CD block, and the 4 MB mode for the buffer below. It doesn't
   rely on the game's cart setting, which can be mode 00 when `backup = cart` is
   global.
3. It asks for a disc and waits for a button. Nothing starts by itself, because
   the ripper goes in Recent like any game, so Run last game or autostart can
   launch it.
4. It authenticates the disc (`cdboot_auth`), reads the TOC (`cdboot_read_toc`) and
   the IP header, and shows the title, the track count and the size.
5. It reads sectors into the buffer and has the MCU write them.
6. It writes the `.cue` last, removes the `.rip` marker and offers another disc.
   Reset returns to the menu, as from any game.

## Data path

```
 Saturn drive -> CD block -> SH-2 (ripper) -> cart SDRAM -> MCU -> SD
```

### Saturn reads the disc

The same commands as `cdboot_read_ip`, in a loop: play from the start FAD, wait for
sectors in the selector, pull them from `CDB_DATA` (0x25818000) with Get Sector
Data (0x6300), check HIRQ and the status for errors.

- `cd_set_size` has to select raw 2352-byte sectors. `cdboot.c` only uses codes 0
  and 3; the code for 2352 must come from the CD block manual.
- A 1x read is 75 sectors/s (176 KB/s) and a 2x read 150 sectors/s (353 KB/s), so
  650 MB takes about 74 or 37 minutes. The progress screen has to show this.

### The buffer

A ring in cart SDRAM at offset `0x200000`, Saturn `0x22200000`, which
`Drive diagnostics` already uses and which nothing else in the tree does. It holds
27 slots of 32 sectors in 2 MB.

32 raw sectors are 75,264 bytes, exactly 147 SD blocks, so each write stays on a
512-byte boundary. 27 slots hold about 5.8 s at 2x, to ride out SD write pauses.

This is option A of the earlier plan and needs no FPGA change. If the reading rules
it out, the fallback is a 1x read, then a FIFO in the FPGA. The mailbox can carry
commands but not data: one sector is 1,176 words.

### MCU writes the file

Three new commands, the only change to `mcuapp`. Roughly 300-600 of the 1,420 free
bytes, to be measured when built. Saves come first: if fixing them on hardware needs
that room, the ripper waits.

| Command | Argument | Does |
|---|---|---|
| `MC_FILE_OPEN` | 0 create, 1 append | Opens the path at `MSG_ADDR`, making its folder. Reply 0, or negative |
| `MC_FILE_WRITE` | slot number | Writes one 75,264-byte slot, then syncs if asked. Reply 0, or negative |
| `MC_FILE_CLOSE` | none | Closes. Reply 0, or negative |

The commands know nothing about ripping. The ripper builds the `.cue` and the `.rip`
marker itself and writes them through the same commands, with a byte count in the
buffer for those short files. An old `mcuapp` answers -1, and the ripper says it
needs newer firmware.

`ss_call` waits for the MCU, and an SD pause there would stall the read. The ripper
posts a write and goes on reading, checks `SS_CMD` between sectors, and only blocks
when the ring is full. If the CD block's buffer fills meanwhile, the read slows but
loses nothing, assuming the CD block stops taking sectors; check this on hardware.

## Output format

```
/SAROO/ISO/<Title>/<Title>.cue
/SAROO/ISO/<Title>/<Title>.bin
/SAROO/ISO/<Title>/<Title>.rip     while unfinished
```

- One `.bin` with all tracks. `parse_cue` in `mcu/disc.c` reads `FILE`, `TRACK`,
  `INDEX` and `PREGAP`; a Redump-style multi-file layout isn't needed.
- The 2-second pregap on track 1 is written as zeros, as in `emu/mkdisc.py`.
- The name comes from the IP header (title, product number and disc number),
  sanitised for FAT32, with a fallback if it can't be read. Two discs of a set must
  not collide.
- Subchannel data isn't stored. `disc.c` doesn't read it.

## The image

A new folder, `firmware/ripper/`, with its own Makefile and linker script, sharing
`cdboot.c`, `hal.c`, `conio.c` and the Latin font from `saturn/` at build time. It
needs no CJK font.

- The IP header reuses what `saturn/sysid.S` includes from `saturn/sega/`: the
  security code and all the area codes, so any console boots it. `emu/mkdisc.py`
  writes only a header and isn't bootable.
- A new builder makes the `.cue` and `.bin`. How the BIOS finds the first-read file
  on a disc must be taken from a known image and checked in Mednafen.
- Give it a distinct product ID, so `saroocfg.txt` can address it. With `backup =
  cart` global it would otherwise mount an empty card for that ID: set `backup = off`
  for the ID, or accept the empty folder.

## Failure and resume

- A bad sector is retried 8 times (proposal), then written as zeros and listed in a
  log beside the image. The final screen says the rip isn't clean.
- The `.rip` marker holds the last sector known to be on the card, updated every
  few MB after a sync. On a matching disc the ripper offers to resume from there.
- The `.cue` appears only after the `.bin` is complete, so a partial rip can't
  mount as a game.
- A button cancels and leaves the marker.
- The ripper compares the size from the TOC with the free space before starting, if
  the MCU's bytes allow it; otherwise a full card shows as a write error.

## Risks

- **The channel.** Only a hardware reading shows whether this path sustains 353
  KB/s beside the SD writes. Phase 1 measures the Saturn's side, not the MCU's.
- **Audio tracks.** `cdboot.c` only reads data. Whether CD audio can be routed to
  the selector, rather than only to the audio output, must come from the manual and
  a test. If not, the ripper does data tracks only and says so, which breaks games
  with CD music.
- **Mailbox during a game.** `svc_thread` handles commands in a loop and the
  diagnostics use the mailbox with the real drive selected, but no game has sent one
  after a boot. Test it in phase 2. A Reset within 30 s of the boot has the
  hidden-header behaviour noted for Manage saves.
- **Copy protection.** The rip can't copy the ring, and doesn't need to: images play
  through the emulated CD block. A disc that hides sectors from a plain read won't
  match a dump, and the screen shouldn't claim a good rip.
- **New rips in the list.** Check whether the menu rescans `/SAROO/ISO` on Reset, or
  only at power-on.
- **Drive wear, slow cards.** Long reads on an old drive are slow and may fail. The
  progress screen should show when the SD card is what limits the rate.

## Phase 1 diagnostics (written)

Start page, **Drive diagnostics** (`diag_run` in `saturn/menu.c`,
`cdboot_read_toc` in `saturn/cdboot.c`, `MC_DIAG` in `mcu/main.c`). It:

- Times 1000 `ss_call(MC_AREA, <the console's own area>)`, a no-op, with
  `SS_TIMER`, and reports the average. `SS_TIMER` is assumed to tick at 1 MHz:
  `SSMaster.v` adds 1 every 100 FPGA clocks and the FPGA clock is the 50 MHz
  oscillator times 2 (`mainpll.v`). That comes from the RTL, not a
  measurement; the log also gives the ticks counted during a 20 ms `msleep`
  (timed by the SH-2's FRT), which should read near 20000.
- Bursts 16-bit reads, then writes, then a checked read-back over 2048 words
  x 8 passes at Saturn `0x22200000` (SDRAM offset `0x200000`), from loops
  copied to work RAM so instruction fetches stay off the A-bus. The area is
  unused by the code in the tree (the list/meta/message/info/log/path blocks
  are at `0x80000`-`0xc7000`, the RAM cart at `0x400000`-`0x7fffff`, packs at
  `0x800000` up, `ssfirm.bin` and its font below `0x80000`); the test saves
  what it overwrites and puts it back. This measures the buffer's Saturn side with
  no FPGA change. The code shows only that the path exists and what it will report;
  the rate it can sustain next to the SD writes and the 1x/2x drive is not known
  until it runs. The MCU's side of the same memory (a `f_write` from it) is not
  measured here.
- Reads the TOC from the real drive: drive on, wait for it to settle, Get
  TOC (`0x0200`), 102 words of 32 bits from the data port, End Transfer. A
  disc that is still being read answers with the WAIT flag and is asked again
  for 5 s. No disc, a drive that isn't ready and errors are reported on screen
  and in the log. The drive is switched off afterwards, as the CD row does.
- Sends the text to the MCU (`MC_DIAG`, `0x010b`: the text at `MSG_ADDR`),
  which appends it to `/SAROO/fw_bootlog.txt`. An MCU without the command
  answers -1, which the menu reports as "not logged". The file is rewritten
  by the boot log when the menu starts after a game, so read it first.

## Phasing

1. Run Drive diagnostics on hardware and read the log. **Code written, not run on
   hardware.**
2. A bootable image that prints a line, sends one `MC_DIAG` after the boot, switches
   to the real drive and reads its TOC. Mednafen first for the boot, then hardware.
3. The file commands, with a test in `fwtest.py`. Write a test pattern from the
   Saturn and measure the rate into the SD card.
4. One data track to a `.bin`. Compare it with a known image of the same disc.
5. All tracks, audio if it can be read, the `.cue`, the marker and resume.
6. Progress screen, cancel, error log. A hardware pass over a set of discs, including
   an audio CD and a disc that fails retries.

## Testing

1. **Hardware.** Rip a known Redump disc that is also on the SD card, then compare
   each track with `cmp` or a hash. This is the real test.
2. **`fwtest.py`.** The MCU commands: create, append, full card, old-MCU reply.
3. **Mednafen.** The boot through our CD-block code, the screens, and the read loop
   against a synthetic disc. It can't check the real drive's timing.

## Open questions

- The raw sector size code, and whether audio can be read.
- Whether a rip should also write a `saroocfg.txt` entry, or that stays manual.
- Whether the ripper image ships in the install or is copied by hand.
