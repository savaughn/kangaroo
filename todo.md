# Outstanding work

Sorted from lightest to heaviest lift. Nothing here is implemented unless
marked done. Almost every firmware item needs a hardware run; the emulator
cannot check drive timing, pack load time, or the real boot path.

## 0. Housekeeping

- [x] Commit `firmware/SD_SAVES.md`, which is untracked, or delete it.
  Trivial.

## 1. Run last selected game (light)

Quick resume of the most recently played game.

- The MCU already keeps a recent list, `recent_at()` and `recent_add()` in
  [mcu/main.c](firmware/mcu/main.c). Index 0 is the last game played.
- Add a menu entry (or a button) that calls `boot_index(recent_at(0))` in
  [saturn/menu.c](firmware/saturn/menu.c). The Recent view already boots from
  this list, so the change is mostly UI.
- Open question: is it an entry at the top of All, a Start-page row, or a
  button?

**Done (startup shortcut):** holding L and R at start-up boots the first
entry of the Recent view, which is the last game played. It skips the disc
check. It is in [saturn/menu.c](firmware/saturn/menu.c), builds clean, and is
untested on hardware. If Recent is empty, the menu comes up as usual. The
menu entry is still open.

Test: Mednafen for the menu path; hardware for the boot.

## 2. Mailbox round trip and TOC logging (rip phase 1, removed 2026-11-09)

Written as Drive diagnostics on the Start page, then removed with the rip plan.

From [firmware/RIP_TO_SD.md](firmware/RIP_TO_SD.md), phasing step 1.

- Time one `ss_call` round trip with `SS_TIMER`.
- Read the TOC from the drive into `/SAROO/fw_bootlog.txt`.
- Writes nothing to SD. The result chooses the rip channel (A, B or C).

Test: hardware only.

## 3. On-screen pack-check message (light to medium)

From [firmware/PACK_CHECK_MESSAGE.md](firmware/PACK_CHECK_MESSAGE.md).

- Add an `MC_PACK` command and a `MOUNT_PACK` reply bit. Run the check
  before `video_blank()` so the message can be drawn.
- Keep a fallback in `boot()` if the menu and firmware versions don't match,
  so the pack still loads.
- A 10,805-sector pack takes 16.4 s on hardware, so the black screen looks
  like a hang today.
- Do this before item 5 and item 4, which both move pack loading.

Test: hardware, with `cart_boot` both ways.

## 4. Autostart last selected game (medium)

Boot the last game on cold power-on, with a way back to the menu.

- Setting: `[global] autostart = last` in `/SAROO/saroocfg.txt`, read with
  `cfg_get` as `cart_boot` is.
- Only on a cold boot (`HELLO_COLD` in `MC_HELLO`), not on Reset. Otherwise
  a game's own Reset would relaunch the game forever.
- Way back to the menu: hold a button at power-on. The menu already does
  this for "Checking the CD drive (hold a button for the menu)" in
  [menu.c](firmware/saturn/menu.c). A Reset from a game already shows the
  menu, because the pending-game window is 30 s after `MC_BOOT`.
  Holding L and R now boots the last game instead (item 1), so the menu
  escape must be a different button.
- Depends on item 1 (the same "last game" lookup) and benefits from item 3
  (an autostart without a pack message looks like a hang).
- Risk: a boot loop if the game fails. Autostart should fall back to the
  menu after one failed attempt and log why.

Test: hardware only. Power-on with autostart on, with a button held, and
with a game that fails to boot.

## 5. Translation pack picker on Z (medium)

Your request: a modal on Z showing the game's path, info, matching packs,
and a choice of a pack or None.

- Saturn: `PAD_Z` is defined in [main.h](firmware/saturn/main.h) but not used
  in `handle()`, so Z is free. The modal can reuse `menu_modal` and the
  `info` pattern.
- MCU: a command to list packs. Today `trans_load()` in
  [mcu/trans.c](firmware/mcu/trans.c) tries exact names only, so enumerating
  `/SAROO/TRANS/` and the adjacent `.lang` is new. Pack metadata comes from
  the MTCH section, which `trans.c` already parses.
- Send the image path and product ID to the menu, through a shared block
  like `INFO_ADDR`.
- Store the choice per game. Either a `trans = none|<name>` key in
  `saroocfg.txt`, or a separate `/SAROO/trans.txt`. The second is simpler,
  since writing back to `saroocfg.txt` needs a parser that keeps comments.
- Build on item 3.
- Open questions: per-game storage, and what the info panel shows beyond
  path, product ID and version.

Test: hardware and Mednafen (`--pack`).

## 6. MCU and ssfirm updates from the menu (medium to heavy)

- The FPGA update path is the model: `MC_FPGA_CHECK` and `MC_FPGA_UPDATE`.
- Flashing the MCU itself needs a bootloader design, because an interrupted
  write can brick the cart. Today these come from the Mac through
  `install.sh`.

## 7. Rip disc to SD (abandoned 2026-11-09)

Abandoned: the console can't read a disc's audio tracks. The record is in
[firmware/RIP_TO_SD.md](firmware/RIP_TO_SD.md). What follows is the old entry.

- Now a homebrew disc image in `/SAROO/ISO` that boots like a game, then copies
  the disc in the real drive. No menu change.
- Needs three MCU file commands (roughly 300-600 bytes, estimated) and a read
  rate from item 2. The buffer is cart SDRAM, with a FIFO in the FPGA as the
  fallback.
- Then: the image builder, the read loop, the cue writer, the resume marker,
  the progress screen, and cancel and error logging.
- Hardware only for the drive, so test with a known Redump disc and compare
  with `cmp`.

## 8. Save to SD via BIOS backup hook (heavy, second)

Design: [firmware/SD_SAVES.md](firmware/SD_SAVES.md), route B.

**Role:** covers only games run in `1m`, `4m` or `rom:` cart mode, where the
RAM or ROM cart holds the slot and item 9 cannot run. Not a replacement for
item 9. Starts after item 9 works on hardware.

**In scope**
- Hook `BUP_*` at `0x06000358` with a resident handler in work RAM.
- Serve saves from SD, using the same file layout and `.BUP` export as item 9.
- Flush safety as below.

**Out of scope**
- Games outside cart mode. Item 9 covers them.
- Direct backup-hardware access, which this route cannot intercept.
- Any change to the FPGA.

**Reference, not a port**
- `SAROO/Firm_Saturn/game_save.c` and `SAROO/tools/savetool/bup_format.h`.
  Its design is useful, but it depends on upstream's patch-based firmware and
  its license is unchecked. Do not copy code across without checking.

**Open work**
- Disassemble the stock BIOS for the `BUP_*` entry points and format
  signature. The BIOS is not in the repo.
- Check whether the resident handler fits in work RAM beside the drive
  buffers in `mcu/drive.c`.
- Power-loss safety: write to a temp file, keep a `.bak`, and never overwrite
  with an empty buffer.

**Test:** Mednafen first for the redirect and round trip. Then hardware, with
a game in `1m`, `4m` and `rom:` mode that writes a save, resets, and keeps it.

## 9. FPGA emulated backup cart (heavy, first)

Design: [firmware/fpga/SAVES.md](firmware/fpga/SAVES.md), approach A.

**Role:** the main save route. Covers every game that is not in `1m`, `4m` or
`rom:` cart mode. Depends on FPGA Phase 1, and needs a new bitstream.

**Order of work**
1. Mednafen spike: confirm the backup-cart ID, base address, odd-byte stride
   and format signature. Use Mednafen's backup-cart code and the stock RTL in
   `rtl/`. Do not invent values. No RTL before this.
2. FPGA: decoded backup-RAM window, served from a reserved SDRAM region
   through the Phase 1 scheduler. Simulate it.
3. MCU: load the image from SD on mount, track dirty ranges, flush with an
   atomic write, and expose the region to the Saturn side.
4. Hardware bring-up with the checks in `firmware/fpga/TESTPLAN.md`.

**Save files**
- Default export: one `.BUP` per save, so a PC save tool reads it without
  conversion. Use the header in `SAROO/tools/savetool/bup_format.h`.
- Optional second export: a raw card image for emulators.
- Layout on SD: one `.BUP` file per game, as in `SD_SAVES.md`. Decided. The
  whole-card image in `fpga/SAVES.md` is replaced by this for the SD copy.

**Out of scope:** games in `1m`, `4m` or `rom:` cart mode (item 8), and
games that save to console internal memory, which is unchanged by design.

**Power-loss safety:** atomic flush (temp file, rename), a `.bak` of the last
good image, and a journal of the dirty region so a mid-flush cut cannot
corrupt the whole image.

**Test:** the Mednafen spike proves the BIOS Backup Manager detects the
device and round-trips a save across reset. Hardware then checks detection,
persistence across reset, and that a `.BUP` read by a PC tool matches.

## 10. Hardware testing and open issues (open-ended)

- Run the untested games in [firmware/PATCH_MATRIX.md](firmware/PATCH_MATRIX.md).
  Only six of the ASR-patch games have run on hardware.
- Investigate issue #341, a hypothesis in [firmware/DESIGN.md](firmware/DESIGN.md)
  that has not been tested.

## 11. Unplanned gaps (heaviest, no design)

From the README "Not yet" list: MPEG card commands, CD+G subcode, modem
games, and cheat or debugger hooks.

## Proposed: time played per game (not scheduled)

Draft: [firmware/PLAY_TIME.md](firmware/PLAY_TIME.md). Not started. Comes after
saves if `mcuapp.bin` runs short of room.

---

# Status and test notes (2026-11-01)

Local branch `startup-last-game`, not pushed. Nothing below has run on a
Saturn. "Tested" means `emu/fwtest.py` or simulation only, and no menu screen
has run in any emulator.

| Item | State |
|---|---|
| 0 | Done |
| 1-6 | Committed (`af1a2e4`, `9274214`, `80f17b6`, `a95f87e`, `55e43ce`, `864eacb`). Needs hardware |
| 7, 11 | Skipped by request. Not started, except the rip's measuring step (item 2) |
| 8 | Investigated, not buildable as designed (`d8c1e3d`). The redirect works in Mednafen, but the BIOS restarts when it boots a disc and rewrites the vector, and none of our code runs after that. **Your decision**: patch the game's IP, a slave-CPU agent, or leave these games on console memory (recommended). See `firmware/SD_SAVES.md`. For manual copies of console-memory saves, **Manage saves** on the Start page replaces it: the BIOS Memory Manager over the SD-backed card in `/SAROO/BACKUP/CONSOLE/`, no patch, no resident code. Written and tested in `fwtest` and Mednafen's BIOS (copy both ways); the menu screen and a console have not run it. This route's hook was not built; see 8b for the boot that does install one |
| 8b | Built as the Z panel "Saves: console memory / SD card" row (X toggles; flag file `/SAROO/SDSAVE/<product id>`): SAROO's boot, with two devices: a 64 KB system memory in `SS_SAVE.BIN` (device 0) and the emulated backup cart (device 1, one `.BUP` per save; none if `cart =` names a mode). `saturn/savemem.c`, `mcu/savemem.c`. Tested in `fwtest` and Mednafen's BIOS. On a console: OutRun (Japan) with system memory found its stock save, wrote one, and kept settings through Reset and a power cycle; Dragon Force (USA) saved to both devices. Not offered for `rom:` games or BIOS 1.03. See `firmware/SD_SAVES.md`, "Update 2026-11-03" |
| 9 step 1 | Done (`85d06ab`): `firmware/fpga/SAVES.md`, "Verified contract" |
| 9 step 2 | Committed (`4190182`, fix `8e4e34d`). `tb_bk` seeds 1-20 pass. Quartus setup +0.131 ns at slow 85C, a thin margin. Bitstream: `firmware/fpga/out/rtl/SSMaster.rbf`, not installed |
| 9 step 3 | Committed (`ccc6e11`, review fixes `3f3887f`). `backup = cart`, default off. `fwtest` passes, including power cuts at every sector write. Raw card export skipped; `.BUP` not checked with a PC tool; saves written since the last flush are lost on power-off |
| 9 step 4 | Yours: hardware bring-up. Needs the new bitstream, `backup = cart` and new `mcuapp`/`ssfirm` |
| 10 | Test list below. Nothing run |

## Hardware result, 2026-11-02: do not flash the item 9 bitstream

`firmware/fpga/out/rtl/SSMaster.rbf` (`8e4e34d`) corrupts SDRAM on the cart. With
it, garbled menu text, "Can't open this image", the system menu and a hang at
start-up. The MCU-side test (`mcu/bootdiag.c`, `BOOT_DIAG`) read about 15,700 of
524,288 words wrong and `ssfirm` about 6,150 of 484,246 bytes wrong. The same test
on shipped v0.9: 0 wrong on both, and the flash path was clean on both.

Cause: a glitch on `ST_WAIT`, not SDRAM. `ale_ack` and bus B's `nwait` both drive
that gate and change on the same clock edge. Their paths to the pin differ by 0.09
ns in the good build (`203ed26`) and 1.6 ns in the bad one (slow 85C), and
`SSMaster.sdc` has no output delays, so nothing checks that. The test's values fit:
wrong-once reads return the previous word, and wrong-twice words mostly hold the
last test's data (lost writes). Fixed with `ale_hold`, which keeps the mask on one
more clock. `tb_bk` now checks this and fails on the old logic. The new build
(setup +0.200 ns) is in `firmware/fpga/out/rtl/`. On the cart (2026-11-03) the
MCU-side test reads 0 wrong in SDRAM and `ssfirm`, the menu comes up, and the
scan finds 107 games with no bad paths. Games and the save checks below have
not run on it yet.

Recovered with `BOOT_RECOVER`, which writes `/SAROO/recover/SSMaster.rbf` at
power-on and reads it back. The cart then went to `SSMaster_new_scheduler.rbf`
(`203ed26`) through Update FPGA, and Metal Slug boots and plays. Item 9 and Manage
saves can't be tested on it. `install.sh` no longer stages a bitstream unless
`FPGA_RBF` is set.

## Known limits and open points

- `mcuapp.bin` is 64,116 of 65,536 bytes, so 1,420 bytes are left. The rip's MCU
  commands would use part of that; saves come first.
- Regression (`firmware/fpga/sim/regress.sh`): all `new_*` and `bk_*` runs pass.
  `tb_bk` covered seeds 1-20 at `8e4e34d`.
- Review, not proven: with the window on, `bk_map` stays high one clock after CS0
  deasserts (`SSMaster.v:750`), swapping the SDRAM address briefly. The CS0/CS1
  mix in simulation passes. Watch for this if a CS0 fault shows only in backup
  mode.
- The long-name overflow fix (`3f3887f`) has no test that fails on the old code,
  because the emulator doesn't catch that overflow.
- Save layout, chosen by the orchestrator and open to change: one folder per
  game, one `.BUP` per save, `/SAROO/BACKUP/<product-id>/NAME.BUP`. A `.BUP`
  holds exactly one save, so "one `.BUP` file per game" cannot hold a game with
  several saves. A mounted game would see only its own saves, unlike the shared
  pool of a real cartridge.
- Item 9 spike gaps: no game wrote its own save (only the Memory Manager copy
  ran), multi-block saves are untested, and "Memory available: 8071" after a
  one-block save is unexplained. CS1 timing on the real A-bus is unmeasured.
- Item 9 RTL unknowns: CS1 reads now issue one clock later than CS0, and real
  A-bus timing for CS1 is unmeasured. a stored byte uses `SS_WR0`, matching the CS0 lane wiring.
  Nothing in the repo shows which strobe the SCU asserts for an odd-address byte
  write. If it is wrong, formatting the card fails on hardware.
- For the MCU step: the menu must select cart mode 00 plus `SS_CTRL` bit 14,
  since it defaults to the 4 MB cart. A flush during play shares the SD card with
  disc reads.
- `emu/mednafen/ssrun` with the default `saroo` backend crashes at startup
  because `MEM_STAT` is unmapped in `hostify.py`. `--backend stock` works.
- `firmware/saturn/test` (`cdboot_test`) fails to link on undefined `led_bits`.
  This predates this work and is not fixed.
- Boot-loop guard (item 4) cannot see a failure after FAD 166.
- MCU update (item 6): a power cut between the renames leaves the app as
  `/SAROO/mcuapp.new`. Recover on a PC by renaming it to `mcuapp.bin`. The
  flashed bootloader binary is not in the repo; this relies on its source and
  an earlier hardware file swap.

## Hardware checks

**Item 1, run last game**
- [ ] Empty Recent shows no row. After playing, the row names the game.
- [ ] A and C boot it. X does nothing. The log row still opens.
- [ ] L+R at start-up boots the last game. A long name truncates cleanly.

**Item 2, drive diagnostics.** Read the log before the next post-game menu
start, which rewrites it.
- [ ] Run with a disc, with no disc, and with the tray open.
- [ ] `fw_bootlog.txt` has the calibration line near 20000 ticks, "0 wrong" and
  "restored yes", and the TOC matches the disc.
- [ ] CD and image boots still work afterwards.
- [ ] Record the reading: it decides the rip channel if item 7 comes back.

**Item 3, pack message, `cart_boot` both ways**
- [ ] No pack: no message. Valid pack: message, then the pack is active. Bad
  pack: message, then an unmodified boot.
- [ ] ROM and real-disc boots unchanged. Old menu with new MCU still loads a
  pack. `ff23` is logged. No valid pack was available for an emulator run here.

**Item 4, autostart (`autostart = last`)**
- [ ] Power-on shows the message, then boots. A button held at power-on, or
  pressed in the window, gives the menu. L+R boots at once.
- [ ] Reset in a game gives the menu.
- [ ] A game that fails, then a power cycle: menu plus a log line.
- [ ] ROM cart entry, `cart_boot`, empty Recent, and a disc in the drive
  (autostart wins).

**Item 5, pack picker on Z**
- [ ] Z opens on game rows and does nothing on other rows.
- [ ] Pick a pack and boot. None shows no "Checking" message.
- [ ] `/SAROO/trans.txt` survives a power cycle.
- [ ] An old `mcuapp` says it needs newer firmware.
- [ ] Time the listing with a large first file.

**Item 6, MCU and ssfirm updates**
- [ ] Stage good files in `/SAROO/update`: the rows show sizes.
- [ ] Update the MCU: `.bak` appears and a power cycle boots. Same for ssfirm.
- [ ] A truncated file is rejected. A stock MCU shows the "too old" label.

**Item 9, FPGA backup cart.** Install `firmware/fpga/out/rtl/SSMaster.rbf` first,
and set `backup = cart`. See `firmware/fpga/TESTPLAN.md`, section 6. A format
failure may mean the wrong write strobe (see the unknowns above).
- [ ] On the old bitstream with `backup = cart`: saves stay off, one log line.
- [ ] With `backup = off`, or an explicit `1m`/`4m`/`rom:`: behaviour unchanged.
- [ ] Games that need the 4 MB cart still run if `backup = cart` is set globally.
- [ ] Memory Manager shows Cartridge Memory; a blank card says "not prepared";
  Clear formats it.
- [ ] A game writes a save and it survives Reset and a power cycle.
- [ ] A save spanning several blocks round-trips.
- [ ] A `.BUP` from the SD reads correctly in a PC tool.
- [ ] Pull power mid-flush: the last good save is intact.

**Item 8, Manage saves (Start page).** Needs the new bitstream, MCU app and
ssfirm. See `firmware/fpga/TESTPLAN.md`, section 6.
- [ ] The row opens the BIOS Memory Manager (BIOS stops at the CD player, then
  Up, A); Cartridge Memory shows.
- [ ] Copy internal to cartridge: `/SAROO/BACKUP/CONSOLE/NAME.BUP` appears.
- [ ] Copy cartridge to internal restores a save a game can load.
- [ ] Reset returns to the menu; Recent, autostart and the last game are unchanged.
- [ ] Reset within 30 s of opening it: from the code, the cart header is still
  hidden (`header_hide(30000)`), so the BIOS should come back rather than the
  menu. Reset again after 30 s. Check the card still shows and no save is lost.
- [ ] Old bitstream: the row says "needs the new FPGA". Old MCU: "needs newer firmware".
- [ ] With a disc in the tray (game, audio CD): it is ignored, the CD player screen shows.

**Item 8b, Saves: SD card (Z panel).** Needs the new `mcuapp` and `ssfirm`.
Run on a console only for OutRun (Japan), system memory.
- [x] Z on a game, X: the row reads "Saves: SD card"; `/SAROO/SDSAVE/<product id>` exists.
- [x] Dragon Force: no "not enough backup RAM" warning.
- [x] A game saves; the save survives Reset and a power cycle (OutRun, Japan).
- [x] A game with a stock save in `SS_SAVE.BIN` finds it (OutRun, Japan).
- [ ] X again: console memory returns with its saves unchanged.
- [ ] A game with the 4 MB cart mode (default) runs with the flag on.
- [ ] Flag on with a translation pack.
- [ ] The row on a BIOS 1.03, if one is available: it says the BIOS has no SD saves.
- [ ] Dragon Force Suspend writes to the cart.
- [x] A game offers both devices (system memory and the backup cart): Dragon Force, saved to both.
- [ ] A game with `cart = 4m` and SD saves keeps its RAM cart.
- [x] `.BUP` appears in `/SAROO/BACKUP/<id>/`: `T-12703H/DR_FORCE_00.BUP`, 18,208 bytes.

**Item 10, games from `firmware/PATCH_MATRIX.md`.** About 93 of its 102 discs
are "not tested"; a line count finds 92, so the total is not fully reconciled.
The list below is compiled from the document, which gives no priority order.

- [ ] ASR/A-bus, new bitstream (some need `cart = 1m` per the matrix): Vampire
  Savior; Groove on Fight; NOeL 3; Friends; Dungeons & Dragons Collection; Astra
  Superstars; Magical Night Dreams Cotton 2; Cotton Boomerang; Pocket Fighter;
  King of Fighters '97; Message Navi; Samurai Spirits Zankurou Musouken; Real
  Bout Garou Densetsu; Real Bout Garou Densetsu Special; Super Real Mahjong P7;
  Waku Waku 7; Fighter's History Dynamite; Final Fight Revenge; Marvel Super
  Heroes; Marvel Super Heroes vs. Street Fighter; Cyberbots; Fighting Vipers;
  Pia Carrot e Youkoso!! 2.
- [ ] CD behaviour: In the Hunt; Kaitei Daisensou (listen to the music); Gotha;
  Terra Cresta 3D; Hebereke's Popoitto; Batman Forever; Game no Tatsujin 2;
  Shichuu Suimei Pitagraph (hangs in the emulator).
- [ ] Game bug, cart open-bus: Die Hard Trilogy; Whizz; Kidou Senshi Z Gundam
  Zenpen Zeta no Kodou; Croc: Legend of the Gobbos (USA).
- [ ] Unclear: Tamagotchi Park; Heart of Darkness (prototype); Vandal Hearts
  (JP); Bio Hazard; Manx TT SuperBike; Ultimate Mortal Kombat 3; Phantasy Star
  Collection.
- [ ] Other discs of titles already run: Metal Slug (V1.002); King of Fighters
  '96 (4M, 5M); X-Men vs. Street Fighter (1M, 2M); Fighters Megamix (1M, 2M,
  Europe, USA RE, USA); Hissatsu Pachinko Collection (original).
- Blocked: King of Fighters '95 and Ultraman need a ROM dump. Pad Nifty, Habitat
  II and Dragon's Dream need a modem.

**Issue #341.** `firmware/DESIGN.md` suspects the cross-update between the two
per-bus caches in `cacheblk.v`, and says this is untested. This experiment is a
suggestion, not from the document, and whether the CRC loader is on disk was not
checked.
- [ ] Control: run the #341 CRC loader on the stock bitstream. If it does not
  fail, raise the time budget, because otherwise the test says nothing.
- [ ] Run two scheduler bitstreams that differ only in that cross-update (A
  keeps it, B removes it), with the same budget and at least two runs each.
  Record the time to first CRC error and the count.
- Result: A fails and B does not, repeatably, supports the suspect. Both failing
  at about the same rate refutes it. No failure in the budget is inconclusive.




# Start Menu and Main UI Improvements

Start menu:

1. remove update mcu/ssfirm
2. Remove the build information header text
3. put versions in Software Info
4. remove opening instructions (A: open) and (A: run)
5. update "Manage Saves" to "Manage System Memory"
6. Update the kangaroo title to "Kangaroo v\<version number>-\<builddate>"
7. remove Systems Setting header text (not the title text at top of screen)
8. ~~do we still need drive diagnostics?~~ Removed 2026-11-09 with the rip plan.
9. add UI settings entry
   1. Visible tabs (allow users to disable 3 out of 4 tabs in any combination)
   2. Default tab to open to
       a. default tab selected
       b. last tab used
    3. safe area (top and bottom): on is the current margins applied and off is with them removed.
10. system setting to auto-boot when cd is inserted or always show menu
   
Main UI:
1. save last position in each tab
2. research a new CD tab when a disc is inserted
    a. what can it display?
     b. show disc settings (enable translations, save location: system or emulated memory)
    c. run button
3. fast button. do we even support it? Doesn't seem to launch differently.

Game Z-menu:
Allow per game override for save location (system memory or emulated memory)

## Implementation status (2026-11-04)

Implemented; hardware verification pending:

- Main title is version only; Start hint says Settings. The compact Settings menu contains Software, System, User Interface, Manage System Memory, and About.
- Software is a full screen with versions/build dates and FPGA update. About contains the project description, SAROO credit, and repository address.
- System rows: CD startup auto-boot, physical-disc translations, system-memory saves, cart LED.
- User Interface: five independent shown/hidden tab choices (including CD), one default-tab selector (visible tab or Last Used), and one Enable Safe Area toggle. At least one tab stays visible. Existing preferences migrate to the new four-byte `/SAROO/ui.cfg` format.
- Each tab remembers its page/cursor during the menu session, including an open category. CD participates in fixed-default and last-used selection.
- CD page: title, product/version, area, translations, save location, Refresh and Run. It uses manual refresh; insertion is not monitored while the physical drive is off. Disc options use existing global physical-disc settings.
- Game Z screen: game title, location and product/version header; save and translation overrides; matching packs as indented scrolling rows without a page counter. Only the pack list shows “No translation packs found” when empty.
- Save overrides persist per product ID; ROM-cart games remain excluded. Translation enablement persists independently of pack selection in `/SAROO/trans-mode.txt`; use-settings preserves the existing automatic/saved-pack policy.
- Fast mode is supported and skips emulated seek and sector delays.

Validation: both firmware builds pass. MCU binary is 63,236 bytes (65,536-byte limit). Preference/override regression checks were updated and Python syntax passes; execution remains unverified due to the previously observed host Unicorn SIGILL during memory mapping. No emulator screenshot tests were run.

Hardware checks:

- [ ] Settings menu, Software/FPGA confirmation, About, and compact screen spacing.
- [ ] Five-tab visibility, including CD alone; fixed-default/Last Used persistence; combined safe area.
- [ ] Tab cursor/category restoration and CD Refresh/Run after switching tabs.
- [ ] System row order, CD startup toggle, and held-button boot bypass.
- [ ] Game metadata, save/translation overrides, pack selection, and scrolling through a long pack list.

# Bugs
- [x] Holding a button to prevent launching the disc: checked before a ready-drive return and included in the startup bypass. Hardware verification pending.