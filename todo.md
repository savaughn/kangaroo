# Outstanding work

Sorted from lightest to heaviest lift. Nothing here is implemented unless
marked done. Almost every firmware item needs a hardware run; the emulator
cannot check drive timing, pack load time, or the real boot path.

## 0. Housekeeping

- [ ] Commit `firmware/SD_SAVES.md`, which is untracked, or delete it.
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

## 2. Mailbox round trip and TOC logging (rip phase 1, light)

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
  `/SAROO/TRANS/` and the adjacent `.eng` is new. Pack metadata comes from
  the MTCH section, which `trans.c` already parses.
- Send the image path and product ID to the menu, through a shared block
  like `INFO_ADDR`.
- Store the choice per game. Either a `trans = none|<name>` key in
  `saroocfg.txt`, or a separate `/SAROO/trans.txt`. The second is simpler,
  since writing back to `saroocfg.txt` needs a parser that keeps comments.
- Build on item 3.
- Open questions: per-game storage, and what the info panel shows beyond
  path, product ID and version.

Test: hardware and Mednafen (`--eng`).

## 6. MCU and ssfirm updates from the menu (medium to heavy)

- The FPGA update path is the model: `MC_FPGA_CHECK` and `MC_FPGA_UPDATE`.
- Flashing the MCU itself needs a bootloader design, because an interrupted
  write can brick the cart. Today these come from the Mac through
  `install.sh`.

## 7. Rip disc to SD (heavy)

From [firmware/RIP_TO_SD.md](firmware/RIP_TO_SD.md).

- Needs a bulk channel. The mailbox is too slow for sector data (about 390
  million words for a 650 MB disc). Options are an SDRAM window (A) or a FIFO
  (B) in the FPGA, chosen after item 2.
- Then: the Saturn read loop, the cue writer, the resume marker, the menu
  entry and progress screen, and cancel and error logging.
- Hardware only for the drive, so test with a known Redump disc and compare
  with `cmp`.

## 8. Save to SD via BIOS backup hook (heavy)

From [firmware/SD_SAVES.md](firmware/SD_SAVES.md), route B.

- Needs a disassembly of the stock BIOS to get the `BUP_*` entry points and
  the format signature. The BIOS is not in the repo.
- Needs a resident handler in work RAM, which may not fit beside the drive
  buffers in `mcu/drive.c`.
- Games that touch backup hardware directly still write to console NVRAM.
- Power-loss safety: write to a temp file, keep a `.bak`, and never overwrite
  with an empty buffer.

## 9. FPGA emulated backup cart (heavy)

From [firmware/fpga/SAVES.md](firmware/fpga/SAVES.md), approach A. This is the
recommended long-term route, and it depends on FPGA Phase 1 and a new
bitstream. Item 8 becomes a fallback for cart-less setups if this lands.

## 10. Hardware testing and open issues (open-ended)

- Run the untested games in [firmware/PATCH_MATRIX.md](firmware/PATCH_MATRIX.md).
  Only six of the ASR-patch games have run on hardware.
- Investigate issue #341, a hypothesis in [firmware/DESIGN.md](firmware/DESIGN.md)
  that has not been tested.

## 11. Unplanned gaps (heaviest, no design)

From the README "Not yet" list: MPEG card commands, CD+G subcode, modem
games, and cheat or debugger hooks.
