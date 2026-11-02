# On-screen message during the pack check

Implemented (the plain message; the optional progress is not). Not run on
hardware: only `emu/fwtest.py` and a Mednafen build check were run here. The
sections below were the plan; "Things to check" now carries what the code showed.

## Problem

Booting a game with a large translation pack leaves a black screen while the
MCU checks the pack. A 10,805-sector pack took 16.4 s on a physical Saturn, and
the 3,293-sector Rayearth pack should take about 5 s. It looks like a hang.

## Why the screen is black

The check runs after the menu has already cleared the display:

1. `menu.c` shows `Loading ...` and calls `MC_MOUNT`.
2. `handover()` calls `video_blank()`, which clears the display and video memory.
3. The boot stub in `crt0.S`, now running from work RAM, sends `MC_BOOT`.
4. `boot()` in `mcu/main.c` calls `trans_load()`, and the stub waits for it.

Drawing at step 4 isn't practical. The stub is small, the menu's video state is
gone, and video memory must stay empty for the game.

## Proposed change

Run the check before `video_blank()`, while the menu can still draw.

1. Add a menu command, such as `MC_PACK`, that runs `trans_load(image_path)` and
   `disc_region_arm()`, moved out of the non-ROM, non-real-disc paths in `boot()`.
2. Add a `MOUNT_PACK` reply bit to `MC_MOUNT`, set when a pack file exists at
   either search path. Check with `f_stat`, so games without a pack never show
   the message.
3. In `menu.c`, after `MC_MOUNT` and before `handover()`:

   ```c
   if(cart & MOUNT_PACK)
   	menu_status(&menu, "Checking translation pack ...");
   ss_call(MC_PACK, 0);
   ```

   Send `MC_PACK` even without a pack, so the region arm still runs.
4. Keep `trans_load()` out of `boot()` for those paths so the check runs once.

`MOUNT_FAST` is `0x8000` and `MOUNT_CARTBOOT` is `0x4000`, and `0x3000` holds the
cart type, so `0x0800` looks free for `MOUNT_PACK`. `mount_game()` returns -1 on
failure, and `menu.c` tests `cart<0`, so check the sign still works.

## Things to check

Answers from the code:

- **Command and reply bit:** `MC_PACK` is `0x010c`; the used command numbers are
  `0x0101`-`0x010b` and `0x0110` (`MC_TRACE`), and `0x010b` is `MC_DIAG`.
  `MOUNT_PACK` is `0x0800`. `mount_game()` returns the cart type (`0x1000`-`0x3000`),
  optionally `MOUNT_CARTBOOT` (`0x4000`), and now `MOUNT_PACK`; the largest reply is
  `0x7800`. The menu's `ss_call()` returns `(short)SS_ARG`, so only a reply with bit
  15 set is negative: `-1` is the only such value, `MOUNT_FAST` (`0x8000`) is request
  only, and `cart<0` still means failure. The menu masks the reply with `0x3000`
  for the cart mode, and `game_cart` is stored before the bits are added.
  `MOUNT_PACK` is not set for a ROM-cartridge game.
- **Pack lookup:** `trans_pack_exists()` (`mcu/trans.c`) does `f_stat` on the
  `.eng` beside the image, then on `/SAROO/TRANS/<id>_<version>.eng` (this one
  reads sector 150 for the IP version). It validates nothing, so a pack that
  fails the check still shows the message and then boots unmodified.
- **`boot()` and the fallback:** `pack_run()` does `trans_load()`,
  `disc_region_arm()`, stores the elapsed time in the static `pack_us` and sets
  `pack_done`. `boot()` calls it only if `pack_done` is clear, in the two paths that
  loaded the pack before: `BOOT_CART` and the plain image path. The real-disc path
  (`BOOT_REAL_DISC`: it calls `trans_reset()`) and the ROM path (`rom_path`: the ROM
  replaces the menu at CS0) never loaded a pack and still don't; `MC_PACK` is a no-op
  for a ROM game. `boot()` logs `pack_us` in event `0x23` after `cdb_log_reset()`,
  so the measured time survives. `pack_done` and `pack_us` are cleared by
  `mount_game()`, at the end of `boot()`, by the real-disc path and by the
  non-game `MC_HELLO`. An old menu never sends `MC_PACK`, so `boot()` loads as
  before; a new menu on an old MCU gets `-1` for `MC_PACK` (logged as an unknown
  command) and a reply without `MOUNT_PACK`, so it shows no message.
- **`cart_boot`:** `MC_PACK` runs after the mount and before `MC_BOOT`. The `BOOT_CART`
  path then skips the load, the Saturn resets, and `ssfirm`'s `MC_HELLO` takes the
  `game_pending` branch, which calls `drive_stop_all()`, `cdb_init()` and
  `drive_disc_changed()` but not `trans_reset()`. The only `trans_reset()` calls
  are in `mount_game()`, the real-disc `boot()` path, the non-game `MC_HELLO`
  and `trans_load_file()` itself (the start of a load, and a rejected pack), so the pack stays loaded.
- **Menu memory at `0x02800000`:** `ssfirm.bin` is 0x76396 bytes with its font;
  the linker script puts text, data and bss (and the diagnostics buffers) in
  `0x02000000`-`0x02010000` (from the ELF symbols), the stack in work RAM. Nothing else in `menu.c` or
  `cdboot.c` addresses cart memory except `LIST`/`MSG`/`INFO` at
  `0x22080000`-`0x220a1000` and the diagnostics scratch at `0x22200000`.
  The pack occupies `0x02800000` up to 8 MiB, past all of these.
- **Diagnostics and RAM cart modes:** the scratch window `0x22200000`
  (2048 words) is in the ROM-cart half, below the RAM cart (`0x02400000`-
  `0x027fffff`) and the pack. The RAM cart modes only change how the FPGA maps
  Saturn addresses in `0x02400000`-`0x027fffff` (`ss_cs0_type` in
  `SSMaster.v`: 1 MB mode aliases the lower bits); `0x02800000` and up is
  unaffected. The 4 MB RAM cart sits below the pack in SDRAM offsets.
- **MCU writes at that point:** the MCU writes SDRAM through its own FSMC window
  (`st_ram_addr` is built from the MCU's control register, not `SS_CTRL`), so it
  doesn't depend on the Saturn's CS0 mode or on `SAROO_EN`, and a Saturn
  access arbitrates through `memhub`. The menu runs from `0x02000000` and
  doesn't touch the pack region. This is from the RTL and the code, not a hardware test.
- **`trans_reset()` ordering:** `mount_game()` resets, then `MC_PACK` loads, then
  nothing resets before the game (see `cart_boot` above). The plain image path
  has no reset between `MC_PACK` and the handover (`handover()` only sends
  `MC_BOOT`). If the menu is left without booting (the user backs out), the next
  `MC_MOUNT` or `MC_HELLO` resets it.
- **Emulator:** `emu/mednafen/saroo/host.c` calls `trans_reset()`,
  `trans_load`/`trans_load_file` and `disc_region_arm()` itself in
  `saroo_power_on()`. It doesn't use `boot()` or the new command, so it is
  unchanged. `emu/mednafen/build.sh` builds; one game (Amagi Shien) ran for
  12 s. No `.eng` pack was present in `~/saturn-scratch`, so no pack run was done.
- **`fwtest.py`** checks `MOUNT_PACK` (set only for the game with a `.eng`
  file; the test card's file is not a valid pack), that `MC_PACK` then `MC_BOOT`
  (plain and `BOOT_CART`) loads once, that `MC_BOOT` alone still loads, and that a
  new mount clears the flag. It counts the `menu: pack check` console line.

## Optional: progress

`ss_call` spins on `SS_CMD`, so the menu could instead poll a progress word that
the MCU writes in shared memory, such as at `INFO_ADDR`, and draw a percentage.
Start with the plain message, and add this only if 5 s still feels too long.

## Testing

On a physical Saturn, with `cart_boot` set both ways:

- Game with no pack: no message, and boot time is unchanged.
- Game with a valid pack: message shows, then the game boots with the pack active.
- Pack that fails the check: message shows, then the game boots unmodified.
- ROM cartridge entry and real-disc boot: unchanged.
- A game whose region needs the patch: still boots.
- `ff23` still reports the load time in `fw_bootlog.txt`.
