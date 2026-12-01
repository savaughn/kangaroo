# FPGA Phase 1: flashing and hardware tests

Do the steps in order and stop at the first failure.

## Results (Japanese Saturn, Kangaroo firmware)

| Date | Test | Bitstream | Result |
|---|---|---|---|
| 2026-10-31 | 0 | rebuilt stock | Pass: OutRun (JP) and Amagi Shien as before |
| 2026-10-31 | 1 | new | Pass: menu, both games, 10 min of play, other games loaded |
| 2026-10-31 | 2 | new | Pass: all six games ran with no issues |
| 2026-10-31 | 2 (A/B) | rebuilt stock | 5 of 6 fail; see below |

Test 2 on each bitstream (same card, firmware and `saroocfg.txt`):

| Game | Stock | New |
|---|---|---|
| Fighters Megamix (Japan) | runs | runs |
| King of Fighters '96 (Japan) (1M) | blue error screen: "the extended RAM cartridge is not inserted correctly" | runs |
| Metal Slug (Japan) (Rev A) | same RAM cart error | runs |
| Street Fighter Zero 3 (Japan) | same RAM cart error | runs |
| X-Men vs. Street Fighter (Japan) (1M) | graphics corruption, crash at the menu | runs |
| Samurai Spirits - Amakusa Kourin (Japan) | same RAM cart error | runs |

The error screen is the game's own check of the cart's ID and RAM. Read
at the game's ASR0 setting, the stock design returns wrong data, which
matches the simulation (about half of stock reads late at NW=3).

## Files

| File | What |
|---|---|
| `out/stock/SSMaster.rbf` | Build output, not in the repository (see `BUILD.md`). The stock source (`SAROO/FPGA`), rebuilt with our Quartus. Use it to check the toolchain. |
| `out/rtl/SSMaster.rbf` | Build output, not in the repository. The new scheduler. |
| `../../reference/v0.9/SAROO/update/SSMaster.rbf` | The shipped SAROO v0.9 bitstream: **the way back**. MD5 `1ff99c0e427ebe5c4c91bb060fd74d7d`, 122 527 bytes. |

## Flashing

The FPGA update is done by SAROO's own **MCU app**
(`Firm_MCU/Main/spi1_fpga.c: fpga_update`), not by the bootloader. Our
`mcuapp.bin` doesn't contain it, so with our firmware on the card,
`/SAROO/update/SSMaster.rbf` is ignored.

To flash:

1. **Put SAROO v0.9 firmware on the card.** Back up ours as
   `mcuapp_kangaroo.bin` / `ssfirm_kangaroo.bin`, then copy
   `reference/v0.9/SAROO/mcuapp.bin` and `ssfirm.bin` to `/SAROO/`.
2. **Put the bitstream on the card** at `/SAROO/update/SSMaster.rbf`.
   All three bitstreams are in `/SAROO/fpga/` on the card, so later
   rounds don't need the Mac.
3. **Flash.** Power on. SAROO's menu shows an extra upgrade item at the
   bottom; select it.
   - It erases and writes the configuration flash, deletes
     `/SAROO/update/SSMaster.rbf`, and asks for a power cycle.
   - Don't power off while it writes.
4. **Power-cycle.** The new FPGA image is now loaded.
5. **Put our firmware back** for testing (`mcuapp_kangaroo.bin` →
   `mcuapp.bin`, `ssfirm_kangaroo.bin` → `ssfirm.bin`). The ASR tests need
   our patch-free firmware: SAROO's would patch the games.

Check that it flashed: `/SAROO/update/SSMaster.rbf` should be gone. A
`._SSMaster.rbf` left behind is macOS metadata from the copy, not the
bitstream; delete it.

To go back, flash `/SAROO/fpga/SSMaster_v0.9_shipped.rbf` the same way.

Recovery depends on the MCU still being able to reach the FPGA's
SPI-flash register (FSMC `0x16`), because the update is written through
the FPGA:

- The new design doesn't touch that path; the only register change is
  the new read-only `0x2e`.
- If the cart doesn't come back at all, the fallback is JTAG with a
  USB-Blaster and `out/<build>/ssmaster.jic`.
- So flash the rebuilt stock bitstream first (test 0). It proves the
  path works with our toolchain before anything new goes on the cart.

## Tests

### 0. Toolchain check: rebuilt stock

Flash `out/stock/SSMaster.rbf`, then boot OutRun (JP) and Amagi Shien
with our `mcuapp.bin`/`ssfirm.bin`.

Pass: both behave exactly as they do with the shipped bitstream.

### 1. New bitstream: no regressions

Flash `out/rtl/SSMaster.rbf`, then:

- Boot the menu, OutRun (JP) and Amagi Shien: same as test 0.
- Run the SAROO SDRAM test, if the bootloader's debug flag for it is
  set (`mem_test` over 8 MB at boot).
- Play for 10 minutes and use the menu to load a few more games.

### 2. ASR-patch games, unpatched

Our `ssfirm.bin` has no patch table, so these games already run without
their ASR patch. Run each one on both bitstreams (in either order: the
2026-10-31 run did the new one first, to save a flash). Expected:

- **Stock:** wrong graphics or sound, a hang at the first cart access, or
  a black screen.
- **New:** the game runs.

| Game | ID | `saroocfg.txt` | Where the cart is used |
|---|---|---|---|
| Fighters Megamix (Japan) | `GS-9126` | | character select, first fight |
| King of Fighters '96 (Japan) | `T-3108G` | `cart = 1m` | title, first fight |
| Metal Slug (Japan) | `T-3111G` | `cart = 1m` | mission 1 |
| Street Fighter Zero 3 (Japan) | `T-1246G` | 4M (default) | first fight |
| X-Men vs. Street Fighter (Japan) | `T-1226G` | 4M | first fight |
| Samurai Spirits - Amakusa Kourin (Japan) | `T-3116G` | `cart = 1m` | first fight |

Note what happens in each. A game that still fails with the new
bitstream: record the screen and the `0x2e` reading (test 3).

### 3. Diagnostics register

FPGA register `0x2e`, as the MCU sees it at `FPGA_BASE + 0x2e`:

- **High byte:** Saturn reads that weren't ready in time, or accesses
  that arrived while the previous one was still busy. It should stay 0 in
  every game in test 2.
- **Low byte:** refreshes that had to interrupt the A-bus. Expect 0.

`mcuapp.bin` logs it with the CD-block state snapshot, about once a second
while the game sends commands. To read it, play the game, press Reset to
return to the menu, and look in `/SAROO/fw_bootlog.txt` for the last
`event ff30` line: the first number is the high byte and the second is the
low byte, both in hex. `00ff 00ff` means the stock bitstream, whose register
reads `0xffff`. The counters clear on FPGA reset, so note whether they survive
Reset before comparing games.

A non-zero high byte means one of the A-bus assumptions in DESIGN.md
section 2 is wrong. The most likely is RD not leading CS. That would be
fixed in the guard, not with patches.

### 4. Issue #349: RAM cart set up the way Sega documents

Use TrekkiesUnite118's RAM-cart Cinepak test from issue #349 (not yet in
`tests/`; Phase 0). It sets ASR0 as Sega's documents say.

Pass: it plays without corruption on the new bitstream. It is expected
to fail on stock.

### 5. Issue #341: CRC errors after hours

Use TrekkiesUnite118's CRC loader from issue #341. Run it on the new
bitstream for at least 4 hours, ideally overnight, then count CRC
failures.

The stale-cache bug fixed in `cacheblk.v` (DESIGN.md section 1) is the
suspected cause. Pass: zero failures. For comparison, a run on stock
should show the reported failures.

### 6. Backup RAM cart (SAVES.md steps 2 and 3)

(Test 7, Saturn-side writes, is at the end of this file.)

The window, the MCU's load and flush, and the menu bit are written; none of it
has run on a console. CS1 timing on the real A-bus is unmeasured. Needs the new
bitstream, the new `mcuapp.bin` and `ssfirm.bin`, and `backup = cart` for the
test game in `/SAROO/saroocfg.txt` (use a game with no `cart =` line). Read
the UART log (`log = 1`) for the lines quoted below.

Detection and the mode switch:

- `backup = cart` on the **stock** bitstream: UART says "backup: off (old FPGA)"
  and the game gets the 4 MB cart as before.
- With the new bitstream, the game's mount says "backup: /SAROO/BACKUP/<id>:
  0 saves" and the game gets no 4 MB cart. Boot it by the usual path and with
  `cart_boot = 1`: the menu must set `SS_CTRL` bit 14 in both.
- A game with `cart = 1m`/`4m` and `backup = cart` shows no Cartridge Memory
  and logs "backup: off (cart mode set)"; one with neither setting is unchanged.
- `backup = sd` is not implemented ([../SD_SAVES.md](../SD_SAVES.md)): it is read as
  off, and a game with `cart = 1m`/`4m`/`rom:` keeps its cart and console memory.

The card as the BIOS sees it (Memory Manager, from the CD player screen):

- Cartridge Memory is listed, formatted, "Memory available" 8071 (the BIOS counts
  the largest save that would still fit, list overhead included: SAVES.md).
- The saves in `/SAROO/BACKUP/<id>/` are listed with their names and sizes. Put
  `.BUP` files there from a PC tool, and from an earlier session's flush.
- Copy an internal save to the cartridge; wait one second without a game
  running: UART "backup: wrote NAME", and `NAME.BUP` is on the SD card.
- Remove a save from the cartridge, then press Reset: `NAME.bak` exists,
  `NAME.BUP` does not.
- Read FPGA `0x30`/`0x32`: bit 0 set and the counter moved after a copy.

A game that saves:

- Save, press Reset (not power off): the save is on the SD card, the next boot
  of the game finds it. Then power off at once after a save (a few hundred ms)
  and see whether the save is lost: expected, documented.
- Save while the game streams data (FMV, a level load): the flush waits until
  the stream ends; no disc read errors, no audio glitch around the flush.
- A `.BUP` copied from the SD card to a PC save tool reads and matches the
  Memory Manager's name, comment and size.

Manage saves (Start page; needs the new bitstream, MCU app and ssfirm; the
menu screen has not run in any emulator):

- Start page, **Manage saves**, A: the screen lists what to do; B cancels and
  nothing changes. A: the console resets and the BIOS stops at its CD player
  screen, with no disc running. Up, A opens the Memory Manager.
- Cartridge Memory is listed and formatted. With a `.BUP` in
  `/SAROO/BACKUP/CONSOLE/` it shows that save.
- Copy an internal save to the cartridge, wait 1 s: UART "backup: wrote NAME",
  `/SAROO/BACKUP/CONSOLE/NAME.BUP` is on the SD card.
- Copy a save from the cartridge to System Memory: it is restored, and a game
  that uses it finds it.
- Press Reset: the menu comes back; the log shows the flush and Recent, the
  autostart marker and the last game are unchanged.
- Stock bitstream: the row says "needs the new FPGA" and does nothing. Old MCU
  app with the new menu: "needs newer firmware".
- With a disc in the tray (a Saturn game, and an audio CD): the console is
  expected to ignore it and stay at the CD player screen. Note what it does.

Power loss during a flush (the part the emulator can only model by sector):

- Pull the card or the power with the UART showing "backup: wrote" in progress
  several times; each remount must show either the old or the new save, never
  neither. A leftover `FLUSH.JNL` is cleared by the next mount ("backup:
  recovered NAME").

### 7. Saturn-side write test

Nothing above writes the cart from the Saturn and reads it back in bulk:
the games in test 2 would not show one wrong bit in a million words, and
the MCU-side SDRAM test doesn't use the A-bus. This test decides whether
the late write sampling (DESIGN.md section 3.4) matters on our console,
and checks it once a bitstream with it exists.

The tool is RAMCART-Stress from tpunix/SAROO pull request 387
(`tools/RAMCART-Stress`, a jo engine project with Windows build scripts;
not built here yet). It sets Sega's ASR0, writes and reads the whole cart
with CD loads running, and re-reads every error to sort it:

- **STORED BAD:** the wrong word is in the RAM. The write took bad data.
- **READ BAD:** the RAM is right and one read was wrong. The read was late.

It destroys the cart RAM, and a failing cart timing can damage anything
in the SDRAM, the backup cart included. Copy `/SAROO/BACKUP` off the card
first.

Run it for at least 20 runs with CD load on, then 20 with it off, on:

1. **The bitstream on the cart now** (data taken in the `ss_wr_start`
   clock). Any STORED BAD means our console has the late data line too.
   Zero in 40 runs means it is at least much rarer here.
2. **The bitstream with the late sampling** (`out/rtl/SSMaster.rbf` as
   built on 2026-11-30, MD5 `e02755ec…`; timing met, never flashed), after
   it has passed the MCU-side SDRAM test. Pass: zero errors of either
   kind.

Its tests 11 and 12 (the 8 MB above the cart, and AA24) are outside what
Kangaroo sets up. Test 11 writes 0x22800000 up, where Kangaroo keeps
translation data, so boot the disc with no translation pack. Test 12
needs the MCU's ROMCTL command, which the Kangaroo MCU doesn't have; its
result there doesn't count either way.
