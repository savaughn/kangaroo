# On-screen message during the pack check

Not implemented. This is a plan for later.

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

- **Boot log:** `boot()` calls `cdb_log_reset()`, and the `ff23` load-time event
  comes after it. Keep the measured time in a static so `boot()` can still log it.
- **Menu memory:** the pack's BLOB is copied to Saturn `0x02800000` while the menu
  is still running. Confirm that the menu uses no memory there.
- **CS0 mode:** confirm that the MCU can write cart RAM at that point, before the
  stub sets the final `SS_CTRL`.
- **`trans_reset()`:** `mount_game()` calls it, so the pack must load after the
  mount, and no later code may reset it before the game starts.
- **`ssfirm` and `mcuapp` must match:** an old menu with new firmware would never
  send `MC_PACK`, and the pack would silently not load. Either install both
  together or have `boot()` load the pack if `MC_PACK` didn't run. The fallback
  is safer.
- **Emulator:** `emu/mednafen/saroo/host.c` loads the pack in its own start-up
  code and doesn't run the menu, so the message can only be seen on hardware.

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
