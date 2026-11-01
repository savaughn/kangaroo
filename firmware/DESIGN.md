# Custom cart firmware: design

Goal: run games on the SAROO hardware with no per-game memory patches. The
hardware stays as it is: STM32H750 MCU, Cyclone IV EP4CE6 FPGA, and one
16-bit SDRAM at 100 MHz.

## Why SAROO needs patches

`Firm_Saturn/game_patch.c` has about 80 per-game fixes. The open issues
(236 at the time of writing) fail in the same ways. Almost every patch
traces back to one of three layers.

### 1. FPGA: cart RAM latency is not bounded (largest group)

- One SDRAM serves both the Saturn A-bus (bus A) and the MCU (bus B).
  `memhub.v` handles one command at a time. Bus A gets priority only when
  a new command is picked, so it can't interrupt an MCU command that is
  already running.
- Refresh fires on a fixed counter every 7.81 µs (`tsdram.v`,
  `reg_sdram = 0x30d`), even while the Saturn is mid-access.
- In the worst case, a Saturn access waits for an MCU command, then a
  refresh, then its own row activate. That is roughly 200 ns (my estimate
  from the timing parameters in `tsdram.v`). The FPGA asserts `SS_WAIT`,
  but games that program SCU ASR0/ASR1 without external wait ignore it, so
  they read bad data.
- tpunix says this can't be fixed and that ASR patches are required
  (issue #349, comment in Chinese). A commenter there replies that WASCA
  passes the same test with modern SDRAM. That suggests it is a scheduling
  problem, not a limit of the chip.
- **Patches this explains:** the ASR NOPs and rewrites (DND2, Noel 3,
  Friends, Astra, Cotton 1/2, SF Zero 3, Metal Slug, KOF96/97, Samurai
  Spirits 3/4, Real Bout, SRMP7, Megamix, Fighting Vipers).
- **Issues this explains:** #349 (RAM cart set up the way Sega's docs say
  corrupts data) and probably #341 (CRC errors on file loads after hours;
  tpunix: "looks like the FPGA firm has some problem"). The two per-bus
  caches in `cacheblk.v` update each other on writes. That cross-update is
  my first suspect for #341. It is a hypothesis, not yet tested.

**Fix:** a new SDRAM scheduler.
- Saturn requests can interrupt MCU traffic. MCU traffic is split into
  short bursts.
- Refresh is postponed while the A-bus is busy. JEDEC lets up to 8
  refreshes be postponed, and they run in a batch when the A-bus goes
  idle.
- Rows are kept open for the Saturn's sequential accesses.

Target: every Saturn read finishes inside the no-wait window, whatever
the game writes to ASR.

### 2. MCU: the CD drive model is not real enough

- SAROO seeks instantly and streams 1,000–11,000 sectors/s. The drive
  status steps are faked with tunable delays: `play_delay`, `pend_delay`
  and `sector_delay` (tpunix explains the state sequence in #210).
- **Patches this explains:** the "game checks PAUSE state → infinite
  loop" group (Amagi Shien, Hebereke Popoitto, Hissatsu Pachinko,
  Pitagraph) and Kaitei Daisensou's lost music.
- **Issues this explains:** music transitions cut out or come back
  (#338, #357: Batsugun, Garegga, Virtua Cop 1/2), BGM missing (#376,
  #381, #22), Kingdom Grandprix hangs (#277), Sol Divide's scratchy BGM
  (#210), and an AV converter that loses sync because loads are too fast
  (#369).

**Fix:** model the drive's timing instead of tuning delays.
- Seek time follows from the distance travelled.
- The sector clock runs at a real 1x/2x rate.
- Status and PEND follow the real sequence (PAUSE → BUSY → SEEK → PLAY
  → BUSY → PAUSE).
- CDDA end-of-track is raised from the audio position.
- Buffers, filters and partitions behave the way the CD block docs say.
- A "fast" mode stays available per game, but accurate is the default.

**As built (`mcu/drive.c`).** Each number comes from the real drive
(`tests/cdtiming/results/run2`) or, where that has no data, from
Mednafen's CD block:
- Play, seek and pause read BUSY for 20 ms (real: 11–30 ms), then SEEK.
  Seek time is fitted to the measured seeks: +300 sectors 96 ms, +2000
  619 ms, about 700 ms for a full outward seek and 990 ms inward.
- From the first report after a play or seek, the position is the
  target, with the CD-ROM flag clear. The command's own reply still has
  the old position (real seek4). Virtua Cop 1/2 and Terra Cresta 3D wait
  for this.
- While reading, the reported FAD is the last sector + 1. At the end of a
  range the status is BUSY, PEND comes 14 ms later, and PAUSE 30 ms after
  the end.
- The periodic report (and SCDQ) follows the sector rate while the disc
  is reading or paused, and comes every 16.6 ms otherwise (Mednafen).
- Authentication answers with the current status. Reports then read
  ffff, CSCT comes at 127 ms and EFLS at 4.45 s (real). Mednafen finishes
  in about 0.13 s, so on ours everything after the BIOS's auth runs 4.33 s
  later. `emu/mednafen/batch.py` shifts our inputs by that much.
- Seek to position 0 stops the disc: BUSY with every position field ff,
  STANDBY 34 ms later, and a pause from there seeks back to FAD 150
  (Mednafen). Galaxy Fight stops its music this way when Start is pressed
  and waits for STANDBY; treating it as a pause hung the game.
- A track/index play with index 0 starts at index 1, not in the pregap,
  and Init without the reset bit raises no HIRQ (both Mednafen).
- Get data raises only DRDY. EHST comes at End Data Transfer, and only
  after a sector transfer. Get-then-delete removes all requested sectors
  when the command is issued (Mednafen; OutRun on hardware).

### 3. Things that need cart features, not patches

- ROM carts (KOF95, Ultraman): map the `.BIN` into cart space as
  read-only in the FPGA, instead of copying it at boot.
- 1 MB vs 4 MB RAM cart and cart ID: a generic setting, picked from the
  game's product ID by the menu, with no code changes in the game.
- Modem games (Habitat 2, Pad Nifty, Dragon's Dream): out of scope at
  first.

### What will still need help

- Real game bugs that only show up because the cart reads back
  differently from an empty slot: Die Hard Trilogy's stray write, and
  Whizz and Gundam not setting up VDP1. These may go away once open-bus
  reads behave like an empty slot. If not, they stay as the only patches.
- Cheat and menu hooks (RMENU2, Fenrir, cheats). These are features, not
  fixes.

## Status (2026-10-31)

Phases 2 and 3 are done without FPGA changes: `mcu/` and `saturn/` build
`mcuapp.bin` and `ssfirm.bin`. Instead of patching the BIOS, the menu hands
over through a system reset (see README.md). Both pass the emulator test
(`../emu/fwtest.py`), and OutRun (JP) boots and plays on a Saturn with no
patches.

Phase 1 (FPGA) has a new SDRAM scheduler in `fpga/` (design in
`fpga/DESIGN.md`, results in `fpga/TESTPLAN.md`). On the console, six
ASR-patch games (Fighters Megamix, KOF96, Metal Slug, SF Zero 3, X-Men vs.
SF, Samurai Spirits Amakusa Kourin) run unpatched with it; on the stock
bitstream five of them fail. The MCU now logs the `0x2e` timing counter, but
it hasn't been read on hardware. Still to do: that reading, #349 and the #341
soak.

## Plan

Each layer gets a test that fails on SAROO today, and it is done when that
test passes.

| Phase | Layer | Work | Done when |
|---|---|---|---|
| 0 | test | Collect test ROMs: #341 CRC loader, #349 RAM-cart Cinepak (both by TrekkiesUnite118), plus our own A-bus latency probe. Extend `emu/` so it can drive the new MCU code. | Each fails on stock SAROO, as reported. |
| 1 | FPGA | SDRAM scheduler (above). Fix or remove the cache cross-update. | #349 plays with ASR set as Sega documents. #341 runs for hours with no CRC failures. ASR patches are no longer needed. |
| 2 | MCU | New CD-block core with the drive-timing model, on the GCC build from `mcu-gcc/`. | The PAUSE-loop games boot without patches. Batsugun's boss transition is right. |
| 3 | Saturn | Small menu and loader with no patch table. Cart mode picked from the product ID. | OutRun (JP) and a sample of the patched games boot with the table empty. |

Phase 1 needs Quartus Prime Lite on the Linux machine. It is free and
supports Cyclone IV E. The FPGA bitstream can be updated
from SD (`/SAROO/update/SSMaster.rbf`), and the stock `.rbf` is the way
back. Only SAROO's own mcuapp does the update, so it goes on the card for
one boot (`fpga/TESTPLAN.md`, Flashing).
