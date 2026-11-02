# Rip a disc to the SD card (plan, for review)

Status: proposal, on hold (saves come first). Phase 1 (measure, read the TOC) is
written and awaits a hardware reading; nothing else is implemented. Written 2026-11-01 from a read
of `saturn/cdboot.c`, `mcu/disc.c`, `mcu/fw.h`, `saturn/menu.c` and
`fpga/DESIGN.md`. Nothing here has run on hardware.

## Framing

Kangaroo serves games from images on the SD card (`/SAROO/ISO`, read by
`mcu/disc.c`). A rip is the reverse: copy a disc that is in the Saturn's own
drive onto the SD card, so the image can be played later through the cart
with the same code path. The result should be an ordinary Redump-style
`.cue` + `.bin` pair, so a folder made by a rip plays without any conversion
and can be copied off the card to a PC.

The cart cannot do this by itself. While the Saturn's drive is in use, the
FPGA hands the bus back to the real CD block (see "Boot the CD in the drive"
in `firmware/README.md`). The cart never sees the disc's data. So the
Saturn has to read the sectors, and the cart has to store them.

## Data path

```
 Saturn drive -> CD block -> SH-2 (ssfirm, reads sectors) -> bulk channel -> MCU -> SD
```

### 1. Saturn reads the disc

`saturn/cdboot.c` already does the hard part. `cdboot_read_ip` plays FAD 150,
waits for sectors in selector 0, and copies them out of the CD block data
port `CDB_DATA` (0x25818000) with the Get Sector Data command (0x6300). A rip
uses the same commands in a loop:

- Set the sector length to the full raw 2352 bytes with `cd_set_size`. The
  code for 2352 is not in the source yet: `cdboot.c` uses `cd_set_size(0)`
  for normal reads and `cd_set_size(3)` during authentication, and the
  meaning of each code must be taken from the CD block manual before use.
- Read the table of contents first, to get each track's start, end, and
  whether it is audio or data. `cdboot.c` does not issue a TOC command
  yet; its command code must come from the CD block manual too.
- For each track, play or seek to the start FAD and pull sectors in order
  with Get Sector Data, checking HIRQ and the status for read errors.
- Use Put Sector Data and the selector reset only if the CD block needs
  them back for the BIOS; a rip should not leave the disc state changed
  for the next boot.

Throughput is set by the drive, not the code. A CD-ROM at 1x streams about
176 KB/s (75 sectors/s of 2352 bytes), so a 650 MB disc takes about 74 min
at 1x and about 37 min at 2x. The Saturn drive reads at 1x or 2x, so the
rip takes that long, and the progress screen has to show it.

### 2. Saturn sends sectors to the MCU

This is the open problem. The only Saturn-to-MCU channel in the code today
is the 16-bit mailbox: `SS_CMD`/`SS_ARG` in `saturn/menu.c` `ss_call()` and
`mcu/fw.h`. Each `ss_call` is a full register round trip with a wait for
`SS_CMD` to clear. One raw sector is 1176 words, so a 650 MB disc is about
390 million mailbox words. Even at a few microseconds each, that is far
slower than the drive. The mailbox can carry commands ("start track 3", "sector
5000 done") but not the sector data.

Options, in order of preference:

- **A. Shared buffer in SDRAM.** The Saturn writes a sector block to a
  reserved SDRAM window through the FPGA; the MCU reads it through the
  existing bus and writes it to SD. This needs a new window in
  `fpga/DESIGN.md`'s memory map and a scheduler client for it. It is the
  same kind of client as the backup-RAM window in `fpga/SAVES.md`, so the
  two should be designed together.
- **B. FIFO in the FPGA.** The Saturn writes words into a FIFO register and
  the MCU drains it. Smaller than A, but it has to keep up with the SH-2 and
  the SD writes, so it needs a flow-control flag in the mailbox.
- **C. Mailbox with ack per block.** Keep the mailbox and send one sector per
  handshake. Only viable if measurement shows the round trip is much faster
  than assumed. Measure it first; it is the cheapest to try.

Recommend measuring C on hardware (one `ss_call` round-trip time, measured
with the Saturn timer `SS_TIMER`) before choosing A or B. The answer decides
whether the FPGA needs work.

### 3. MCU writes the image

- The MCU receives the block, appends its bytes to the open `.bin`, and
  adds the sector's position to the `.cue` index as it goes.
- Writes are done in large chunks (a few sectors per `f_write`), not one
  sector at a time, so the SD card's write latency does not gate the drive.
- The `.cue` is written last, after the `.bin` closes, so a half-written rip
  never looks complete.

## Output format

```
/SAROO/ISO/<Game name>/<Game name>.cue
/SAROO/ISO/<Game name>/<Game name>.bin
```

- Track 1 is the data track. Audio tracks are stored as raw 2352-byte
  sectors with `TRACK NN AUDIO`, which `parse_cue` in `mcu/disc.c` already
  reads.
- The 2-second pregap on track 1 is written as zeros, matching what
  `emu/mkdisc.py` does for synthetic discs. Pregaps for later tracks follow
  the `.cue` `INDEX 00` and `INDEX 01` values the rip measured.
- The folder name comes from the disc's IP header (the product number and
  title at `IP+0x20` to `IP+0x40`), with a fallback to the timestamp if the
  header is unreadable. The name is sanitised for FAT32.
- Subchannel (Q) data is not stored. Redump-style images do not need it for
  these games, and `disc.c` does not read it. This should be confirmed on
  one known-good copy before it is relied on.

## Menu flow

- A new entry in the **All** list, next to **Boot the CD in the drive**:
  **Rip the CD to SD**. It runs only when the drive holds a disc.
- The screen shows the disc's title, the track being read, sectors done out
  of total, the current speed, and an estimate of time left.
- Pressing a button cancels. A cancelled rip leaves its folder with a `.rip`
  marker file, and the menu lists it as incomplete. It can be resumed from
  the last whole sector written, or deleted.
- Errors are retried a fixed number of times per sector (proposal: 8) before
  the sector is written as zeros and logged to `/SAROO/fw_bootlog.txt`.
  The `.cue` notes the bad sector range so the image can be checked.

## Failure and power loss

- A power loss mid-rip leaves the `.rip` marker and a partial `.bin`. The
  menu treats it as incomplete. A resume starts at the last sector recorded
  in the marker, which the MCU writes every few megabytes after a
  `f_sync`.
- The `.cue` is only written after the `.bin` is complete, so a partial rip
  is never mounted as a game.
- The Saturn is never reset during a rip. The menu reads the TOC and the
  sectors without `SYSRES`.

## Testing

1. **Hardware, drive only.** Rip a known Redump disc that is also on the SD
   card, then compare the two images with `cmp` or a hash over each track.
   This is the real test; the emulator cannot read a physical disc.
2. **Hardware, channel.** Measure the `ss_call` round trip (C above) and,
   once A or B exists, the sustained block rate into the MCU. Check that
   the SD card keeps up at 2x.
3. **`fwtest.py`.** Unit coverage for the MCU side: the cue writer, the
   resume marker, and the rule that `.cue` appears only after `.bin`.
4. **Mednafen.** Mednafen can serve a synthetic CD and report the same TOC
   and sector order, so the Saturn-side read loop can be checked against a
   known image before it touches hardware. It cannot check the drive timing.

## Risks

- **The channel is the schedule.** If the mailbox is too slow and the FPGA
  needs a window or FIFO, this feature waits on FPGA work. Most of the
  Saturn and MCU code can be written before that.
- **Copy protection.** Some discs read differently on each pass, or hide
  sectors from a plain read. A rip of such a disc will not match a dump.
  The feature should say so instead of claiming a good rip.
- **Drive wear.** Long reads on an old drive are slow and may fail. The
  retry and cancel paths matter more here than anywhere else in the menu.
- **SD write speed.** A slow card limits the rip more than the drive does on
  a 2x read. The progress screen should show the bottleneck.

## Phase 1 diagnostics (written)

Start page, **Drive diagnostics** (`diag_run` in `saturn/menu.c`,
`cdboot_read_toc` in `saturn/cdboot.c`, `MC_DIAG` in `mcu/main.c`). It:

- Times 1000 `ss_call(MC_AREA, <the console's own area>)`, a no-op, with
  `SS_TIMER`, and reports the average. `SS_TIMER` is assumed to tick at 1 MHz:
  `SSMaster.v` adds 1 every 100 FPGA clocks and the FPGA clock is the 50 MHz
  oscillator times 2 (`mainpll.v`). That comes from the RTL, not a
  measurement; the log also gives the ticks counted during a 20 ms `msleep`
  (timed by the SH-2's FRT), which should read near 20000. This is option C's
  measurement.
- Bursts 16-bit reads, then writes, then a checked read-back over 2048 words
  x 8 passes at Saturn `0x22200000` (SDRAM offset `0x200000`), from loops
  copied to work RAM so instruction fetches stay off the A-bus. The area is
  unused by the code in the tree (the list/meta/message/info/log/path blocks
  are at `0x80000`-`0xc7000`, the RAM cart at `0x400000`-`0x7fffff`, packs at
  `0x800000` up, `ssfirm.bin` and its font below `0x76000`); the test saves
  what it overwrites and puts it back. The window is the one the menu already
  uses, so this measures option A's path with no FPGA change. The code shows
  only that the path exists and what it will report; the rate it can sustain
  next to the SD writes and the 1x/2x drive is not known until it runs. Read
  and write are not the whole story for A: the MCU's side of the same memory
  (a `f_write` from it) is not measured here.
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

1. Measure the mailbox round trip on hardware and read the TOC from the
   drive into the boot log. Nothing written to SD yet.
   **Code written, not run on hardware.** See "Phase 1 diagnostics" below.
2. Saturn read loop for one data track, sending to the MCU through the
   chosen channel. Write a `.bin` only; compare against a known image.
3. Full disc: all tracks, audio, the `.cue`, the `.rip` marker and resume.
4. Menu entry, progress screen, cancel, and error logging.
5. Hardware pass over a set of discs, including one audio CD and one
   disc that fails retry.

## Open questions

- Which channel (A, B or C) once the round-trip time is known.
- Whether the rip should keep Q data for discs that need it (none of the
  current targets appear to).
- Whether a rip should also write the `saroocfg.txt` entry, or whether that
  stays a manual step.
