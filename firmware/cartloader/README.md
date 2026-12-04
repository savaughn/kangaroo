# Kangaroo cart loader

Translation packs on a stock Saturn: no SAROO, no modchip. The player needs
their own Japanese disc, Sega's 4 MB Extended RAM Cartridge, and a CD-R of this
loader. The CD-R holds only our code and the packs, no game data.

1. The loader CD-R boots (on stock hardware: the swap trick).
2. The loader copies the chosen pack's BLOB from `PACKS.BIN` into the RAM cart
   and checks its CRC there.
3. It asks for the game disc. The player opens the lid, puts in the game and
   closes the lid, so the drive reads the game's own TOC (CD audio works).
4. It authenticates the disc (`cdboot_auth`), reads the IP and checks the product
   number, version and IP CRC against the pack.
5. It boots the disc with `hook_boot` from `../saturn/savemem.c`, the same boot the
   SAROO menu uses for physical discs (`../REAL_DISC_PACKS.md`): after the BIOS
   loads the first-read file, `read_1st` checks its CRC and puts in the jump to
   the pack.

## Memory

| Where | What |
|---|---|
| `0x06004000` | the loader file as the BIOS loads it; only `crt0.S` and `nocart.c` run here |
| `0x02400000`-`0x027bffff` | the pack's BLOB, linked at `0x02400000` (3.75 MB at most) |
| `0x027c0000` | the loader's code, data and bss, copied here by `crt0.S` |
| `0x027f0000`-`0x027fffff` | stack |

Everything that runs after `hook_boot` starts the BIOS boot has to be in the cart,
because the game's first-read file is loaded over work RAM. `nocart.c` runs before
the cart is known to be there, so it shares `ui.h` (all static) and calls nothing
in the cart part.

## Build

```sh
make                                  # loader.bin, ip.bin (GCC 3.4 from toolchain/)
export CROSS_COMPILE=$PWD/../../toolchain/sh-elf/bin/sh-elf-
W=~/Projects/roo.lang/games/wachenroeder/runtime
D=~/Projects/roo.lang/build/wachenroeder/draft-24
python3 cartpack.py compile -o build/wach/wach_cart.elf $W/boot.c $W/hook.c $W/hook.S $D/sections.c
python3 cartpack.py build -o build/wach/PACKS.BIN \
    --pack $D/wachenroeder.lang build/wach/wach_cart.elf "Wachenroeder (draft-24)"
make disc PACKS=build/wach/PACKS.BIN  # build/Cart Loader.iso + .cue (MODE1/2048)
```

No pack file name goes onto the CD: `PACKS.BIN` holds each pack's product ID,
version and title.

`cartpack.py compile` links a pack's sources at `0x02400000` with roo.lang's SDK
start-up and flags. `build` takes the pack for `MTCH`, `ENTR` and `DISC`, refuses
a pack that needs `FILE`, `FMAP`, `CUES` or `PTCH` (only the SAROO can serve those),
and refuses an ELF whose BLOB size or boot record offset differs from the pack's.
For Wachenröder draft-24, the two BLOBs differ in 336 words, each an address moved
by exactly `0x400000`.

The image is ISO-style 2048-byte sectors, so a burner writes the EDC/ECC.

## Emulator check (2026-11-09)

`emu/mednafen/ssrun` has `--swap T[:DISC]`: tray open at T, closed 1 s later on
that disc of an `.m3u`.

```sh
printf '%s\n%s\n' "$PWD/build/disc/Cart Loader.cue" "/path/Wachenroeder (Japan).cue" > wach.m3u
cd ../../emu/mednafen
./ssrun --backend stock --region jp --cart extram4 --cue wach.m3u --out runs/cl --seconds 165 \
    --swap 32:1 --press 50:start --press 54:start --press 64:a ... --shot-every 5
```

Results with the JP BIOS 1.01:

- `--cart none`: the "No 4 MB RAM cartridge found" screen.
- `--cart extram4`: the pack is copied and its CRC checks in cart RAM about 25 s
  after power-on. After the swap the game boots; the decoder at `0x060343a0` jumps
  to `0x02400718` in the cart; the opening narration and title cards are in English.

## Not known yet (hardware)

- **The real cart.** Mednafen's RAM cart needs no set-up. A real one may need a
  write enable or different `ASR0` timing; `nocart.c`'s write test would catch a
  cart that doesn't keep data, and the CRC check after the copy would too.
- **The swap trick and the second swap.** Mednafen boots a CD-R without it, and its
  CD block authenticates any disc. On a console, the game disc's authentication
  after the lid closes, with the lid switch working again, is untested.
- **Running from the RAM cart.** The SAROO runs the same boot from its SDRAM; Sega's
  cart has its own bus timing.
- **BIOS 1.03** isn't supported by `hook_boot` (`savemem_supported`); the loader
  says so before copying.
- **Copy time.** Reading 32 sectors per seek takes 20-30 s for 1.1 MB in Mednafen.
  One continuous read would be faster.
