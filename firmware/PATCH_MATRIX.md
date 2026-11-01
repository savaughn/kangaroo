# Patch matrix: every game SAROO patches, on the patch-free firmware

SAROO's Saturn firmware fixes games with a table of per-game memory
patches, `GAME_DB game_dbs[]` at the end of
`SAROO/Firm_Saturn/game_patch.c`. It has 73 entries for about 55 games.
This firmware (`firmware/mcu` + `firmware/saturn`) has no patch table.
This document lists every entry and its status on our firmware.

**Builds and dates (2026-10-31).**
- `runs/sample50`: verdicts as of the batch that finished at 20:20 (the
  table in `firmware/COMPAT.md`). The other session started a rerun of
  `sample50` at 20:27. If its verdicts differ, `runs/sample50/summary.md` is
  newer than this table.
- `runs/patchmatrix`: started 20:25 with the `ssrun` built at 20:23
  (md5 `3ae0cc9e943c8255ab9ff0aa9113cdb9`). The first six games, and Real Bout Special, ran
  before the 20:28:31 rebuild (md5 `15c7d157…`: seek-to-0 now stops the disc
  and reaches STANDBY, Init without reset raises no HIRQ, an index-0 play
  starts at index 1). They were rerun into `runs/patchmatrix_rerun`, the
  first four on that build and the last three on the 20:39:55 build (md5
  `75819b94…`). All seven verdicts were unchanged, and the table shows the
  reruns. The other 17 `patchmatrix` games ran on the 20:28:31 build.
- `sample50` rerun (other session, in progress at the time of writing): 27
  of 50 done, with the same verdict as at 20:20 for every one of them.

## Summary

- **Coverage.** All 73 `game_dbs[]` entries are listed. 71 match at least
  one Redump disc (102 discs in all); RMENU2 and Fenrir are homebrew menus
  with no Redump image. Every Japanese disc, plus Croc (USA, area UJE), was
  run in the emulator (64 discs), except 11 pressings whose data track is
  identical to one that was run (the zips' CRCs match; only the audio
  tracks differ) and the SGL Tool Kit disc. The 22 discs not run are
  US/European releases a Japanese console won't boot.
- **Emulator: 57 pass, 4 live, 3 behind** of 64 discs run. Without SAROO's
  patches, our CD block gets as far as Mednafen's own in all but three:
  - **Shichuu Suimei Pitagraph hangs.** After a soft Init our status reads
    PAUSE straight away, while Mednafen reads BUSY for about 200 ms. The
    game waits on that and stops issuing commands. This is the PAUSE-loop
    bug SAROO patches, and the one firmware fix this matrix turned up.
  - D&D Collection Disc 2 (slow loading, about 19 s late; not stuck) and
    Cotton Boomerang (about 3 s late, same screens by eye). Neither is a hang.
- **Hardware:** only Amagi Shien and Hissatsu Pachinko Collection (Rev A)
  are verified, booting unpatched (plus OutRun, which SAROO doesn't patch).
- **The emulator can't answer the hardware question for most entries.**
  37 of 73 entries are ASR/A-bus patches. They need the FPGA SDRAM
  scheduler (`fpga/`) to work on hardware, whatever the emulator says. Six
  of those games have been run on it, and all six work.
  13 of them also need `cart = 1m` in `saroocfg.txt`. The 12 CD-behaviour
  entries and the 3 modem entries should behave on hardware as they do in
  the emulator. The ROM-cart games (KOF95, Ultraman) need a ROM dump to
  test at all. Their two passes only mean both sides stop on the same
  "no cart" screen.
- **Product-ID oddities.** `T-4401G` (a KOF97 entry) is Message Navi in
  Redump, `T-1219G` (Vandal Hearts CN) is Bio Hazard, and `T-10001G` (a
  Kaitei Daisensou entry) is In the Hunt US/EU. All three patches check
  the code before writing, so the other game is left alone. SAROO's
  "cotton1" (`T-9906G`) is Cotton Boomerang.
- **Outside `game_dbs[]`.** SAROO's `saroocfg.txt` gives about 30 more
  games CD timing tweaks (`play_delay`/`sector_delay`). It overlaps this
  table for Final Fight Revenge, Gotha and Batman Forever (JP). Our
  firmware ignores those keys because the drive model replaces them. Those
  games aren't in this matrix.

## How to read the table

- **#**: position in `game_dbs[]`. SAROO compares the table's ID string
  as a prefix of the disc's 16-byte product ID field (`strncmp`), so
  `T-3111G   V1.002` names one revision and `T-1229G` all of them. The
  first match wins.
- **Category**:
  - **ASR/A-bus**: NOPs the game's write of `0x23301ff0` to the SCU A-bus
    register ASR and/or sets the cart to 1 MB (`CS0_RAM1M`). These work
    around the FPGA's unbounded SDRAM latency (DESIGN.md, layer 1).
  - **CD behaviour**: the game depends on CD-block timing or status
    (the PAUSE-loop games, Kaitei Daisensou's music, Terra Cresta 3D).
    DESIGN.md layer 2, which our drive model addresses.
  - **ROM cart**: the game needs a 2 MB ROM cart (KOF95, Ultraman).
  - **modem**: the game probes for the NetLink/Sega modem.
  - **game bug**: a bug that only shows with a cart plugged in (VDP1 never
    set up, Die Hard's stray write to CS0).
  - **menu hook**: homebrew menus redirected to SAROO's CD calls.
  - **unclear**: the source has no comment and the change doesn't
    identify itself. Listed as CD where SAROO's `saroocfg.txt` also gives
    the game CD delays (Gotha, Batman Forever).
- **Disc**: Redump zip in `/Volumes/Backup20TB/Games/Redump - Sega - Saturn
  (2024-11-20)_/`, matched by the product ID in the disc header (offset
  0x20 of the IP), with the header's area codes. Every disc whose ID
  matches the entry is listed.
- **Emulator**: `emu/mednafen/batch.py` verdict, our CD block against
  Mednafen's, with the Mednafen BIOS and cart `auto` unless noted.
  `(s50)` = `runs/sample50`, `(pm)` = `runs/patchmatrix`. **pass**: ours
  reached a screen from the last third of stock's run. **live**: ours
  reached stock's last recognisable screen on time, then gameplay
  differs (checked by eye on `shots.png`). **behind**: ours stopped on an
  earlier stock screen. Neither side applies SAROO's patches.
- **Hardware**: run on the user's Japanese Saturn with this firmware.
- **Expected on hardware**:
  - *needs new bitstream*: an emulator pass says nothing here, because
    Mednafen's RAM cart ignores ASR wait states and doesn't model the
    FPGA's SDRAM latency. On a stock bitstream, these games will likely
    read bad cart data, as they did before SAROO patched them. The FPGA
    scheduler (`fpga/DESIGN.md`) is meant to fix that; `fpga/TESTPLAN.md`
    has the games tried so far. *set `cart = 1m`*: SAROO also
    switches the cart to 1 MB for this game. Our firmware takes that from
    `saroocfg.txt` (`[ID] cart = 1m`), and the default is 4 MB. Mednafen
    picks the right cart itself, so the emulator doesn't test this.
  - *expect as emulator*: the patch works around CD-block or no-modem
    behaviour, which is what the emulator runs with our code, so the
    emulator verdict should carry over (still unconfirmed on hardware).
  - *needs ROM file*: our firmware supports `cart = rom:/SAROO/ROM/x.bin`,
    but no ROM dump is here, and Mednafen needs the same dump for its
    KOF95/Ultraman cart. Both sides were run with `--cart none`.
  - *unknown (cart open-bus)*: depends on what the cart returns where an
    empty slot would read open bus; the emulator doesn't model that.

## Matrix

One row per Redump disc whose product ID matches the entry. Entries with
several discs (regions, revisions, discs of a set) span several rows.

| # | Product ID | SAROO name | Category | Patch function | Disc (Redump) | Area | Emulator | Hardware | Expected on hardware | Notes |
|---|---|---|---|---|---|---|---|---|---|---|
| 1 | `T-1229G` | VAMPIRE_SAVIOR | ASR/A-bus | `VAMPIRE_SAVIOR_patch` | Vampire Savior - The Lord of Vampire (Japan) | J | **pass** (s50) | not tested | needs new bitstream |  |
| 2 | `T-14411G` | GROOVE_ON_FIGHT | ASR/A-bus | `GROOVE_ON_FIGHT_patch` | Gouketsuji Ichizoku 3 - Groove on Fight (Japan) | J | **pass** (s50) | not tested | needs new bitstream |  |
| 3 | `T-22205G` | NOEL3 | ASR/A-bus | `NOEL3_patch` | NOeL 3 - Not Digital (Japan) (Disc 1) | J | **pass** (s50) | not tested | needs new bitstream |  |
|  | | | |  | NOeL 3 - Not Digital (Japan) (Disc 2) | J | **pass** (pm) | not tested | needs new bitstream |  |
|  | | | |  | NOeL 3 - Not Digital (Japan) (Disc 3) | J | **pass** (pm) | not tested | needs new bitstream |  |
| 4 | `T-20109G` | FRIENDS | ASR/A-bus | `FRIENDS_patch` | Friends - Seishun no Kagayaki (Japan) (Disc 1) (Game Disc) | J | **pass** (s50) | not tested | needs new bitstream |  |
|  | | | |  | Friends - Seishun no Kagayaki (Japan) (Disc 2) (Special Disc) | J | **pass** (pm) | not tested | needs new bitstream |  |
| 5 | `T-1245G` | DND2 | ASR/A-bus | `DND2_patch` | Dungeons & Dragons Collection (Japan) (Disc 1) (Tower of Doom) | J | **pass** (s50) | not tested | needs new bitstream |  |
|  | | | |  | Dungeons & Dragons Collection (Japan) (Disc 2) (Shadow over Mystara) | J | **behind** (pm) | not tested | needs new bitstream | Not stuck: same attract sequence about 19 s late (each NOW LOADING is longer), so the fixed Start presses miss the title. Same verdict on the rebuilt ssrun. The disc SAROO's comment names. |
| 6 | `T-1521G` | ASTRA | ASR/A-bus | `ASTRA_SUPERSTARS_patch` | Astra Superstars (Japan) | J | **pass** (s50) | not tested | needs new bitstream |  |
| 7 | `T-9904G` | cotton2 | ASR/A-bus | `cotton2_patch` | Magical Night Dreams - Cotton 2 (Japan) | J | **pass** (pm) | not tested | needs new bitstream |  |
| 8 | `T-9906G` | cotton1 | ASR/A-bus | `cotton1_patch` | Magical Night Dreams - Cotton Boomerang (Japan) | J | **behind** (pm) | not tested | needs new bitstream | Fine by eye: reaches the same stage about 3 s after stock. |
| 9 | `T-1230G` | POCKET_FIGHTER | ASR/A-bus | `POCKET_FIGHTER_patch` | Pocket Fighter (Japan) | JT | **pass** (s50) | not tested | needs new bitstream | Stock itself freezes for the last 77 s (pass compares the same end screen). |
| 10 | `T-1246G` | SF_ZERO3 | ASR/A-bus | `SF_ZERO3_patch` | Street Fighter Zero 3 (Japan) | J | **pass** (s50) | **runs** on new bitstream, fails on stock | needs new bitstream |  |
| 11 | `T-3111G   V1.002` | Metal_Slug | ASR/A-bus | `Metal_Slug_patch` | Metal Slug - Super Vehicle-001 (Japan) | J | **pass** (pm) | not tested | needs new bitstream; set `cart = 1m` |  |
| 12 | `T-3111G   V1.005` | Metal_Slug_A | ASR/A-bus | `Metal_Slug_A_patch` | Metal Slug - Super Vehicle-001 (Japan) (Rev A) | J | **pass** (s50) | **runs** on new bitstream, fails on stock | needs new bitstream; set `cart = 1m` |  |
| 13 | `MK-81088` | KOF95 | ROM cart | `kof95_patch` | King of Fighters '95, The (Europe) | E | not run: E disc, no JP | not tested | needs ROM file |  |
| 14 | `T-3101G` | KOF95 | ROM cart | `kof95_patch` | King of Fighters '95, The (Japan) (1M) | J | **pass** (pm) | not tested | needs ROM file | Run with `--cart none` on both sides (no ROM dump); both stop on the cart-missing screen. |
|  | | | |  | King of Fighters '95, The (Japan) (2M) | J | not run: same data track as (1M) | not tested | needs ROM file |  |
|  | | | |  | King of Fighters '95, The (Japan) (3M) | J | not run: same data track as (1M) | not tested | needs ROM file |  |
| 15 | `T-3108G` | KOF96 | ASR/A-bus | `kof96_patch` | King of Fighters '96, The (Japan) (1M) | J | not run: same data track as (4M, 5M) | **runs** on new bitstream, fails on stock | needs new bitstream; set `cart = 1m` |  |
|  | | | |  | King of Fighters '96, The (Japan) (4M, 5M) | J | **pass** (s50) | not tested | needs new bitstream; set `cart = 1m` |  |
| 16 | `T-3121G` | KOF97 | ASR/A-bus | `kof97_patch` | King of Fighters '97, The (Japan) | J | **pass** (s50) | not tested | needs new bitstream; set `cart = 1m` |  |
| 17 | `T-4401G` | KOF97 | ASR/A-bus | `kof97_patch` | Message Navi (Japan) | J | **pass** (pm) | not tested | not patched by SAROO (ID collision) | Shares `T-4401G` with the KOF97 entry; the patch's code check doesn't match, so SAROO doesn't change it. |
| 18 | `T-3104G` | SamuraiSp3 | ASR/A-bus | `smrsp3_patch` | Samurai Spirits - Zankurou Musouken (Japan) | JT | **pass** (s50) | not tested | needs new bitstream; set `cart = 1m` |  |
| 19 | `T-3116G` | SamuraiSp4 | ASR/A-bus | `smrsp4_patch` | Samurai Spirits - Amakusa Kourin (Japan) (En,Ja,Es,Pt) | J | **pass** (s50) | **runs** on new bitstream, fails on stock | needs new bitstream; set `cart = 1m` |  |
| 20 | `T-3105G` | REAL_BOUT | ASR/A-bus | `REAL_BOUT_patch` | Real Bout Garou Densetsu (Japan) (2M) | J | **pass** (s50) | not tested | needs new bitstream; set `cart = 1m` |  |
| 21 | `T-3119G   V1.001` | REAL_BOUT_SP_v1 | ASR/A-bus | `REAL_BOUT_SP_v1_patch` | Real Bout Garou Densetsu Special (Japan) | J | **pass** (pm) | not tested | needs new bitstream; set `cart = 1m` |  |
| 22 | `T-3119G   V1.002` | REAL_BOUT_SP_v2 | ASR/A-bus | `REAL_BOUT_SP_v2_patch` | Real Bout Garou Densetsu Special (Japan) (Rev A) | J | **pass** (s50) | not tested | needs new bitstream; set `cart = 1m` |  |
| 23 | `T-10001G  V1.000` | KAITEI_DAISENSOU | CD behaviour | `KAITEI_DAISENSOU_patch` | In the Hunt (Europe) | E | not run: E disc, no JP | not tested | expect as emulator |  |
|  | | | |  | In the Hunt (USA) (Beta) (1996-04-11) | U | not run: U disc, no JP | not tested | expect as emulator |  |
|  | | | |  | In the Hunt (USA) | U | not run: U disc, no JP | not tested | expect as emulator |  |
| 24 | `T-15006G  V1.004` | KAITEI_DAISENSOU | CD behaviour | `KAITEI_DAISENSOU_patch` | Kaitei Daisensou (Japan) | J | **live** (s50) | not tested | expect as emulator | Reaches the same stage; the music fix (stage 1, second half) needs checking by ear. |
| 25 | `T-13308G` | ULTRAMAN | ROM cart | `ULTRAMAN_patch` | Ultraman - Hikari no Kyojin Densetsu (Japan) | J | **pass** (s50) | not tested | needs ROM file | Run with `--cart none` on both sides (no ROM dump); both stop on the cart-missing screen. |
| 26 | `T-16509G` | SRMP7 | ASR/A-bus | `srmp7_patch` | Super Real Mahjong P7 (Japan) (3M) | J | **pass** (s50) | not tested | needs new bitstream |  |
| 27 | `T-16510G` | SRMP7SP | ASR/A-bus | `srmp7_patch` | Super Real Mahjong P7 (Japan) (P's Club Special Edition) | J | **pass** (pm) | not tested | needs new bitstream |  |
| 28 | `T-1515G` | WAKU7 | ASR/A-bus | `WAKU7_patch` | Waku Waku 7 (Japan) | J | **pass** (s50) | not tested | needs new bitstream; set `cart = 1m` |  |
| 29 | `GS-9107` | FIGHTERS_HISTORY | ASR/A-bus | `FIGHTERS_HISTORY_patch` | Fighter's History Dynamite (Japan) | JT | **pass** (s50) | not tested | needs new bitstream; set `cart = 1m` |  |
| 30 | `T-1248G` | FINAL_FIGHT_REVENGE | ASR/A-bus | `FINAL_FIGHT_REVENGE_patch` | Final Fight Revenge (Japan) | J | **pass** (s50) | not tested | needs new bitstream | saroocfg.txt also sets sector_delay for it. |
| 31 | `T-1226G` | XMEN_VS_SF | ASR/A-bus | `xmvsf_patch` | X-Men vs. Street Fighter (Japan) (1M) | J | not run: same data track as (3M) | **runs** on new bitstream, fails on stock | needs new bitstream |  |
|  | | | |  | X-Men vs. Street Fighter (Japan) (2M) | J | not run: same data track as (3M) | not tested | needs new bitstream |  |
|  | | | |  | X-Men vs. Street Fighter (Japan) (3M) | J | **pass** (s50) | not tested | needs new bitstream |  |
| 32 | `T-1215G` | MARVEL_SUPER | ASR/A-bus | `MARVEL_SUPER_patch` | Marvel Super Heroes (Japan) | J | **pass** (s50) | not tested | needs new bitstream; set `cart = 1m` |  |
| 33 | `T-1214H` | MARVEL_SUPER | ASR/A-bus | `MARVEL_SUPER_patch` | Marvel Super Heroes (USA) | U | not run: U disc, no JP | not tested | needs new bitstream; set `cart = 1m` |  |
| 34 | `6106664` | MARVEL_SUPER | ASR/A-bus | `MARVEL_SUPER_patch` | Marvel Super Heroes (Japan) (Demo) | J | **pass** (pm) | not tested | needs new bitstream; set `cart = 1m` |  |
| 35 | `T-7032H` | MARVEL_SUPER | ASR/A-bus | `MARVEL_SUPER_patch` | Marvel Super Heroes (Europe) | E | not run: E disc, no JP | not tested | needs new bitstream; set `cart = 1m` |  |
| 36 | `T-1238G   V1.000` | MSH_VS_SF | ASR/A-bus | `mshvssf_patch` | Marvel Super Heroes vs. Street Fighter (Japan) | J | **pass** (s50) | not tested | needs new bitstream |  |
| 37 | `T-1513G` | Amagi_Shien | CD behaviour | `Amagi_Shien_patch` | Amagi Shien (Japan) | J | **pass** (s50) | boots | verified | Boots unpatched on hardware. |
| 38 | `T-13325G` | Tamagotchi_Park | unclear | `Tamagotchi_Park_patch` | Sega Saturn de Hakken!! Tamagotchi Park (Japan) | JT | **pass** (s50) | not tested | unknown |  |
| 39 | `T-1217G` | CYBER_BOTS | ASR/A-bus | `CYBER_BOTS_patch` | Cyberbots - Fullmetal Madness (Japan) (1M) | J | not run: same data track as (2M) | not tested | needs new bitstream; set `cart = 1m` |  |
|  | | | |  | Cyberbots - Fullmetal Madness (Japan) (2M) | J | **pass** (s50) | not tested | needs new bitstream; set `cart = 1m` |  |
| 40 | `GS-9126` | FIGHTERS_MEGAMIX | ASR/A-bus | `FIGHTERS_MEGAMIX_JAP_patch` | Fighters Megamix (Japan) (1M) | J | not run: same data track as (unmarked) | not tested | needs new bitstream |  |
|  | | | |  | Fighters Megamix (Japan) (2M) | J | not run: same data track as (unmarked) | not tested | needs new bitstream |  |
|  | | | |  | Fighters Megamix (Japan) | J | **pass** (s50) | **runs** on both bitstreams | needs new bitstream | Passed on the unmarked pressing; 1M/2M share the data track. |
| 41 | `MK-81073` | FIGHTERS_MEGAMIX | ASR/A-bus | `FIGHTERS_MEGAMIX_USA_patch` | Fighters Megamix (Europe) | E | not run: E disc, no JP | not tested | needs new bitstream |  |
|  | | | |  | Fighters Megamix (USA) (RE) | U | not run: U disc, no JP | not tested | needs new bitstream |  |
|  | | | |  | Fighters Megamix (USA) | U | not run: U disc, no JP | not tested | needs new bitstream |  |
| 42 | `GS-9101` | Fighting_Vipers | ASR/A-bus | `Fighting_Vipers_JAP_patch` | Fighting Vipers (Japan) (Rev A) | J | **live** (pm) | not tested | needs new bitstream | SAROO's patch only matches Rev C, so SAROO runs Rev A unpatched too. |
|  | | | |  | Fighting Vipers (Japan) (Rev C) | J | **live** (s50) | not tested | needs new bitstream | Player select, loading and the fight within 0.7 s of stock. |
| 43 | `MK-81041` | Fighting_Vipers | ASR/A-bus | `Fighting_Vipers_USA_patch` | Fighting Vipers (Europe) | E | not run: E disc, no JP | not tested | needs new bitstream |  |
|  | | | |  | Fighting Vipers (Korea) | TJ | not run: Korean disc (TJ); the Japanese discs were run | not tested | needs new bitstream |  |
|  | | | |  | Fighting Vipers (USA) (5S, 6S) | U | not run: U disc, no JP | not tested | needs new bitstream |  |
| 44 | `GS-9009   V1.000` | Gotha | CD behaviour | `Gotha_patch` | Gotha - Ismailia SenEki (Japan) | JT | **pass** (s50) | not tested | expect as emulator | saroocfg.txt also sets play_delay/sector_delay for it. |
| 45 | `T-7102G` | Terra_Cresta_3D | CD behaviour | `Terra_Cresta_3D_patch` | Terra Cresta 3D (Japan) (2M) | J | **live** (s50) | not tested | expect as emulator | Reaches the same stage. |
| 46 | `GS-9123` | Die_Hard_Trilogy | game bug | `Die_Hard_Trilogy_patch` | Die Hard Trilogy (Japan) | J | **pass** (s50) | not tested | unknown (cart open-bus) | Mednafen reads open bus at CS0; the cart won't. |
| 47 | `T-16103H` | Die_Hard_Trilogy | game bug | `Die_Hard_Trilogy_patch` | Die Hard Trilogy (Europe) (En,Fr,De,Es,It,Sv) | EAL | not run: EAL disc, no JP | not tested | unknown (cart open-bus) |  |
|  | | | |  | Die Hard Trilogy (USA) | TUK | not run: TUK disc, no JP | not tested | unknown (cart open-bus) |  |
| 48 | `GS-7101` | HABITAT2 | modem | `HABITAT2_patch` | Pad Nifty (Japan) | J | **pass** (pm) | not tested | expect as emulator | No modem on either side; both end on the same screen. |
| 49 | `GS-7105` | HABITAT2 | modem | `HABITAT2_patch` | Habitat II (Japan) | J | **pass** (s50) | not tested | expect as emulator | No modem on either side; both end on the same screen. |
| 50 | `GS-7114` | Dragons_Dream | modem | `Dragons_Dream_patch` | Dragon's Dream (Japan) | J | **pass** (s50) | not tested | expect as emulator | No modem on either side; both end on the same screen. |
| 51 | `T-1502H` | Hebereke_Popoitto | CD behaviour | `Hebereke_Popoitto_patch` | Hebereke's Popoitto (Europe) | E | not run: E disc, no JP | not tested | expect as emulator |  |
| 52 | `T-1503G` | Hissatsu_Pachinko | CD behaviour | `Hissatsu_Pachinko_Collection_patch` | Hissatsu Pachinko Collection (Japan) (Rev A) | J | **pass** (s50) | boots | verified | Boots unpatched on hardware. |
|  | | | |  | Hissatsu Pachinko Collection (Japan) | J | **pass** (pm) | not tested | expect as emulator | Original release; the patch's second branch. |
| 53 | `T-1504G` | Hebereke_Popoitto | CD behaviour | `Hebereke_Popoitto_patch` | Popoitto Hebereke (Japan) | J | **pass** (pm) | not tested | expect as emulator |  |
| 54 | `999999999 V1.000` | Heart_of_Darkness | unclear | `Heart_of_Darkness_patch` | Heart of Darkness (Japan) (Proto) (1996-05-31) | JTUBKAEL | **pass** (pm) | not tested | unknown | Prototype; generic ID `999999999`. |
|  | | | |  | SegaSaturn - SGL Tool Kit - Sega 3D Game Library (Japan) | JTUBKAEL | not run: dev-tool disc, not a game | not tested | unknown | Shares the generic ID `999999999`. |
| 55 | `T-9526G` | VANDAL_HEARTS_CN | unclear | `VANDAL_HEARTS_CN_patch` | Vandal Hearts - Ushinawareta Kodai Bunmei (Japan) | J | **pass** (s50) | not tested | unknown | Japanese release; SAROO's patch is for a Chinese translation and checks code first. |
| 56 | `T-1219G` | VANDAL_HEARTS_CN | unclear | `VANDAL_HEARTS_CN_patch` | Bio Hazard (Japan) | J | **pass** (pm) | not tested | likely not patched by SAROO (ID collision) | Shares `T-1219G` with the Vandal Hearts CN entry; the patch's code check decides whether anything is written. |
| 57 | `T-9515H` | WHIZZ | game bug | `WHIZZ_patch` | Whizz (Europe) | E | not run: E disc, no JP | not tested | unknown (cart open-bus) |  |
| 58 | `T-36102G` | WHIZZ | game bug | `WHIZZ_patch` | Whizz (Japan) | J | **pass** (s50) | not tested | unknown (cart open-bus) |  |
| 59 | `T-13315G` | Gundam_Zenpen_Zeta | game bug | `Gundam_Zenpen_Zeta_no_Kodou_patch` | Kidou Senshi Z Gundam - Zenpen Zeta no Kodou (Japan) | J | **pass** (s50) | not tested | unknown (cart open-bus) |  |
| 60 | `T-000001  V0.2.0` | RMENU2 | menu hook | `RMENU2_patch` | not in Redump | ? | no image | – | n/a | Homebrew menu, not a Redump disc. |
| 61 | `CD0000001 V1.000` | Fenrir | menu hook | `Fenrir_patch` | not in Redump | ? | no image | – | n/a | Homebrew menu, not a Redump disc. |
| 62 | `GS-9102   V1.001` | ManX_TT_Super_Bike | unclear | `MANX_TT_SUPER_BIKE_patch` | Manx TT SuperBike (Japan) | JT | **pass** (s50) | not tested | unknown |  |
| 63 | `MK-81210  V1.001` | ManX_TT_Super_Bike | unclear | `MANX_TT_SUPER_BIKE_patch` | Manx TT SuperBike (USA) | UJT | not run: US disc (UJT); the Japanese disc was run | not tested | unknown |  |
| 64 | `MK-81210  V1.000` | ManX_TT_Super_Bike | unclear | `MANX_TT_SUPER_BIKE_patch` | Manx TT SuperBike (Europe) | E | not run: E disc, no JP | not tested | unknown |  |
| 65 | `T-20114G` | PIA  CARROT 2 | ASR/A-bus | `Pia_Carrot_e_Youkoso_2_patch` | Pia Carrot e Youkoso!! 2 (Japan) (Disc 1) (Game Disc) (2M) | J | not run: same data track as (4M) | not tested | needs new bitstream |  |
|  | | | |  | Pia Carrot e Youkoso!! 2 (Japan) (Disc 1) (Game Disc) (3M) | J | not run: same data track as (4M) | not tested | needs new bitstream |  |
|  | | | |  | Pia Carrot e Youkoso!! 2 (Japan) (Disc 1) (Game Disc) (4M) | J | **pass** (s50) | not tested | needs new bitstream |  |
|  | | | |  | Pia Carrot e Youkoso!! 2 (Japan) (Disc 2) (Special Disc) (1M) | J | **pass** (pm) | not tested | needs new bitstream |  |
|  | | | |  | Pia Carrot e Youkoso!! 2 (Japan) (Disc 2) (Special Disc) (2M) | J | not run: same data track as (1M) | not tested | needs new bitstream |  |
| 66 | `T-25403H` | u_m_k3 | unclear | `Ultimate_Mortal_Kombat_3_patch` | Ultimate Mortal Kombat 3 (Europe) (Rev A) | E | not run: E disc, no JP | not tested | unknown |  |
|  | | | |  | Ultimate Mortal Kombat 3 (Europe) | E | not run: E disc, no JP | not tested | unknown |  |
| 67 | `T-9701H` | u_m_k3 | unclear | `Ultimate_Mortal_Kombat_3_patch` | Ultimate Mortal Kombat 3 (USA) | U | not run: U disc, no JP | not tested | unknown |  |
| 68 | `T-8140H` | B_F_T | CD behaviour | `Batman_Forever_The_Arcade_Game_patch` | Batman Forever - The Arcade Game (Europe) | E | not run: E disc, no JP | not tested | expect as emulator |  |
|  | | | |  | Batman Forever - The Arcade Game (USA) | U | not run: U disc, no JP | not tested | expect as emulator |  |
| 69 | `T-8118G` | B_F_T | CD behaviour | `Batman_Forever_The_Arcade_Game_patch` | Batman Forever - The Arcade Game (Japan) | J | **pass** (pm) | not tested | expect as emulator | saroocfg.txt also sets play_delay/sector_delay for it. |
| 70 | `T-1509G` | G_N_T2 | CD behaviour | `Game_no_Tatsujin2_patch` | Game no Tatsujin 2 (Japan) | J | **pass** (pm) | not tested | expect as emulator |  |
| 71 | `T-19501G` | S_S_P | CD behaviour | `Shichuu_Suimei_Pitagraph_patch` | Shichuu Suimei Pitagraph (Japan) (2M) | J | **behind** (pm) | not tested | expect as emulator | **Hangs.** After Init (`0400…050f`) ours answers PAUSE where Mednafen answers BUSY for about 200 ms; the game then sends no more commands (frozen 79 s). This is the PAUSE loop SAROO patches. |
| 72 | `GS-9186   V1.003` | PSO | unclear | `Phantasy_Star_Collection_patch` | Sega Ages - Phantasy Star Collection (Japan) | JT | **pass** (pm) | not tested | unknown |  |
| 73 | `T-5029H-50V1.000` | Croc:LOG | game bug | `Croc_LOG_patch` | Croc - Legend of the Gobbos (Europe) | E | not run: E disc, no JP | not tested | unknown (cart open-bus) |  |
|  | | | |  | Croc - Legend of the Gobbos (USA) | UJE | **pass** (pm) | not tested | unknown (cart open-bus) | Area UJE, so it boots on a JP console; no Japanese Croc in Redump. |

## What each patch does

From `SAROO/Firm_Saturn/game_patch.c` (read with `iconv -f gb18030 -t utf-8`;
the comments are Chinese).

| Patch function | Entries | Category | What it does |
|---|---|---|---|
| `VAMPIRE_SAVIOR_patch` | `T-1229G` | ASR/A-bus | Hooks the loader; the hook NOPs the ASR write (0x06014A52) in the loaded program. |
| `GROOVE_ON_FIGHT_patch` | `T-14411G` | ASR/A-bus | NOPs two ASR writes in the loader (0x200A44, 0x202EB8), then hooks it to NOP two more in the main program. |
| `NOEL3_patch` | `T-22205G` | ASR/A-bus | NOPs the ASR write (0x06035104). |
| `FRIENDS_patch` | `T-20109G` | ASR/A-bus | NOPs two ASR writes. |
| `DND2_patch` | `T-1245G` | ASR/A-bus | NOPs two ASR writes (0x060151A6/AE). SAROO comment says Disc 2; both discs share the ID. |
| `ASTRA_SUPERSTARS_patch` | `T-1521G` | ASR/A-bus | NOPs the ASR write. |
| `cotton2_patch` | `T-9904G` | ASR/A-bus | NOPs the ASR write. |
| `cotton1_patch` | `T-9906G` | ASR/A-bus | NOPs the ASR write. SAROO calls it "Cotton 1"; the ID is Cotton Boomerang. |
| `POCKET_FIGHTER_patch` | `T-1230G` | ASR/A-bus | NOPs the ASR write (0x0602DD68) and rewrites 12 bytes at 0x06013F48 (stores 0x01 then 0x5C to a byte pair, the same values X-Men vs SF's patch writes). |
| `SF_ZERO3_patch` | `T-1246G` | ASR/A-bus | NOPs the ASR write. |
| `Metal_Slug_patch` | `T-3111G   V1.002` | ASR/A-bus | Sets CS0_RAM1M and NOPs the ASR write. |
| `Metal_Slug_A_patch` | `T-3111G   V1.005` | ASR/A-bus | Sets CS0_RAM1M and NOPs the ASR write. |
| `kof95_patch` | `MK-81088`, `T-3101G` | ROM cart | Copies /SAROO/ISO/KOF95.BIN (2 MB) into cart space and jumps through a loader stub. A second branch (code check) NOPs an ASR write in a different build. |
| `kof96_patch` | `T-3108G` | ASR/A-bus | Sets CS0_RAM1M ("1MB RAM cart only") and NOPs the ASR write. |
| `kof97_patch` | `T-3121G`, `T-4401G` | ASR/A-bus | Code check, then either CS0_RAM1M + NOP the ASR write, or (another build) CS0_RAM4M + a code rewrite. |
| `smrsp3_patch` | `T-3104G` | ASR/A-bus | Sets CS0_RAM1M and NOPs two ASR writes. |
| `smrsp4_patch` | `T-3116G` | ASR/A-bus | Sets CS0_RAM1M and NOPs the ASR write. |
| `REAL_BOUT_patch` | `T-3105G` | ASR/A-bus | Sets CS0_RAM1M and NOPs two ASR writes. |
| `REAL_BOUT_SP_v1_patch` | `T-3119G   V1.001` | ASR/A-bus | Sets CS0_RAM1M and NOPs the ASR write. |
| `REAL_BOUT_SP_v2_patch` | `T-3119G   V1.002` | ASR/A-bus | Sets CS0_RAM1M and NOPs the ASR write. |
| `KAITEI_DAISENSOU_patch` | `T-10001G  V1.000`, `T-15006G  V1.004` | CD behaviour | Fixes music lost in the second half of stage 1: replaces two calls so the game reads 0x54F00 bytes from LBA 2462 into cart RAM and copies them from there. |
| `ULTRAMAN_patch` | `T-13308G` | ROM cart | Copies /SAROO/ISO/ULTRAMAN.BIN (2 MB) into cart space and jumps through a loader stub. |
| `srmp7_patch` | `T-16509G`, `T-16510G` | ASR/A-bus | NOPs the ASR write (0x06011208). |
| `WAKU7_patch` | `T-1515G` | ASR/A-bus | Sets CS0_RAM1M, NOPs two ASR writes and rewrites a 40-byte routine at 0x06011E64. |
| `FIGHTERS_HISTORY_patch` | `GS-9107` | ASR/A-bus | Sets CS0_RAM1M and NOPs four ASR writes. |
| `FINAL_FIGHT_REVENGE_patch` | `T-1248G` | ASR/A-bus | NOPs the ASR write. saroocfg.txt also gives it sector_delay = 2000. |
| `xmvsf_patch` | `T-1226G` | ASR/A-bus | Two loader hooks: one NOPs the ASR write, the other replaces two instructions with mov #0 and writes 0x5C/0xFF to two bytes. |
| `MARVEL_SUPER_patch` | `T-1215G`, `T-1214H`, `6106664`, `T-7032H` | ASR/A-bus | Hooks the loader; sets CS0_RAM1M and NOPs two ASR writes (separate addresses for the JP demo). |
| `mshvssf_patch` | `T-1238G   V1.000` | ASR/A-bus | Hooks the loader; NOPs two stores the code check identifies (likely the ASR write). |
| `Amagi_Shien_patch` | `T-1513G` | CD behaviour | NOPs a check: the game waits on PAUSE status and loops forever. |
| `Tamagotchi_Park_patch` | `T-13325G` | unclear | Replaces one instruction at 0x06030EDE with mov #0,r4. No comment in the source. |
| `CYBER_BOTS_patch` | `T-1217G` | ASR/A-bus | Sets CS0_RAM1M; hooks the loader to NOP the ASR write. |
| `FIGHTERS_MEGAMIX_JAP_patch` | `GS-9126` | ASR/A-bus | NOPs the jsr that writes ASR ("game writes the ASR register"). |
| `FIGHTERS_MEGAMIX_USA_patch` | `MK-81073` | ASR/A-bus | NOPs the jsr that writes ASR. |
| `Fighting_Vipers_JAP_patch` | `GS-9101` | ASR/A-bus | NOPs the jsr that writes ASR. Code check: applies to Rev C only. |
| `Fighting_Vipers_USA_patch` | `MK-81041` | ASR/A-bus | NOPs the jsr that writes ASR (EU/US/Korea addresses). |
| `Gotha_patch` | `GS-9009   V1.000` | CD behaviour | NOPs one instruction and changes a byte. No comment; listed as CD because saroocfg.txt also gives Gotha play_delay/sector_delay. |
| `Terra_Cresta_3D_patch` | `T-7102G` | CD behaviour | Changes one byte ("stop the drive"). |
| `Die_Hard_Trilogy_patch` | `GS-9123`, `T-16103H` | game bug | Writes 0xFF to 0x025E7FFF: the game writes to CS0 (cart) where it meant VDP1 VRAM 0x25E7FFFF. |
| `HABITAT2_patch` | `GS-7101`, `GS-7105` | modem | Hooks the loader; NOPs one instruction (separate addresses for Pad Nifty and Habitat II). |
| `Dragons_Dream_patch` | `GS-7114` | modem | Sets one byte (0x06040691 = 1). |
| `Hebereke_Popoitto_patch` | `T-1502H`, `T-1504G` | CD behaviour | Changes the status byte the game waits for (PAUSE loop). |
| `Hissatsu_Pachinko_Collection_patch` | `T-1503G` | CD behaviour | Changes the status byte the game waits for (PAUSE loop). |
| `Heart_of_Darkness_patch` | `999999999 V1.000` | unclear | Code check, then changes a constant 0x04000000 and NOPs one instruction. |
| `VANDAL_HEARTS_CN_patch` | `T-9526G`, `T-1219G` | unclear | Code check at 0x06002F5E, then writes 48 bytes of code to 0x06002D00. For the Chinese translation build. |
| `WHIZZ_patch` | `T-9515H`, `T-36102G` | game bug | Changes one byte so the game sets up VDP1 (the game never does). |
| `Gundam_Zenpen_Zeta_no_Kodou_patch` | `T-13315G` | game bug | Changes one byte so the game sets up VDP1. |
| `RMENU2_patch` | `T-000001  V0.2.0` | menu hook | Points the menu's CD command call at SAROO's bios_cd_cmd. |
| `Fenrir_patch` | `CD0000001 V1.000` | menu hook | Points the menu's CD command call at SAROO's bios_cd_cmd. |
| `MANX_TT_SUPER_BIKE_patch` | `GS-9102   V1.001`, `MK-81210  V1.001`, `MK-81210  V1.000` | unclear | Changes six bytes (0x01->0x03, ...->0x43/0x13). No comment in the source. |
| `Pia_Carrot_e_Youkoso_2_patch` | `T-20114G` | ASR/A-bus | Two-level loader hook; NOPs two ASR writes and one jsr. |
| `Ultimate_Mortal_Kombat_3_patch` | `T-25403H`, `T-9701H` | unclear | NOPs up to four jsr @r8 calls. No comment in the source. |
| `Batman_Forever_The_Arcade_Game_patch` | `T-8140H`, `T-8118G` | CD behaviour | Hooks the loader; rewrites 16 bytes into a loop that polls a flag until it is set. Listed as CD because saroocfg.txt also gives it play_delay/sector_delay. |
| `Game_no_Tatsujin2_patch` | `T-1509G` | CD behaviour | NOPs a bt that loops while a value equals 1 (a wait loop like the PAUSE-loop games; likely CD). |
| `Shichuu_Suimei_Pitagraph_patch` | `T-19501G` | CD behaviour | Changes one byte of a compare: the game waits on PAUSE status and loops forever. |
| `Phantasy_Star_Collection_patch` | `GS-9186   V1.003` | unclear | Hooks the loader; redirects one call from 0x06021B58 to 0x0600083C. |
| `Croc_LOG_patch` | `T-5029H-50V1.000` | game bug | Writes 0xFFFF to the end of VDP1 VRAM (the game does not set up VDP1). |

## Counts

Entries are `game_dbs[]` rows; discs are the Redump discs matching them.
"not run: other" is the SGL Tool Kit disc, the Korean Fighting Vipers and
the US Manx TT; for the last two, the Japanese disc was run.

| Category | Entries | Discs | pass | live | behind | not run: same data | not run: no JP disc | not run: other | no image |
|---|---|---|---|---|---|---|---|---|---|
| ASR/A-bus | 37 | 56 | 35 | 2 | 2 | 9 | 7 | 1 | 0 |
| CD behaviour | 12 | 16 | 7 | 2 | 1 | 0 | 6 | 0 | 0 |
| ROM cart | 3 | 5 | 2 | 0 | 0 | 2 | 1 | 0 | 0 |
| modem | 3 | 3 | 3 | 0 | 0 | 0 | 0 | 0 | 0 |
| game bug | 6 | 8 | 4 | 0 | 0 | 0 | 4 | 0 | 0 |
| menu hook | 2 | 2 | 0 | 0 | 0 | 0 | 0 | 0 | 2 |
| unclear | 10 | 12 | 6 | 0 | 0 | 0 | 4 | 2 | 0 |
| **Total** | **73** | **102** | **57** | **4** | **3** | **11** | **22** | **3** | **2** |

## How to re-run

The project isn't a git repository, and `firmware/mcu` changes often, so
note the `ssrun` build (`stat -f %Sm ssrun; md5 -q ssrun`) with any new
results.

1. Rebuild the emulator against the current firmware:
   `cd emu/mednafen && ./build.sh`.
2. Run the list in the background. One batch at a time; each game takes
   30 s to 2 minutes. Each zip is unzipped into `~/saturn-scratch` and
   deleted afterwards. The library is only read.

   ```bash
   cd emu/mednafen && python3 batch.py patchmatrix.txt --out runs/patchmatrix --short-logs > runs/patchmatrix.out 2>&1
   ```

   `sample50.txt` (into `runs/sample50`) covers the other 40 patched
   Japanese discs. Use `--only "<zip name>"` for a single game.
3. Read `runs/<dir>/summary.md`. Check `live` and `behind` by eye on
   `runs/<dir>/<game>/shots.png` (top row stock, bottom row ours), and
   look at `diff.txt` for the first point where the CD-command logs part.
4. To rebuild this table: match product IDs by reading 0x100 bytes at
   offset 0x10 of each zip's first track (`SEGA SEGASATURN` header, ID at
   +0x20, area at +0x40), then prefix-match the IDs against `game_dbs[]`
   the way `patch_game()` does (first match wins). Merge in
   `runs/*/results.json`.
