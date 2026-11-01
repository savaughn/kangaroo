# Rayearth (Japan) pack prototype

See [RENDERING.md](RENDERING.md) for the SD-image subtitle pipeline and
the VDP2 overlay setup.

This manifest targets the standard Japanese 4M Redump revision (`GS-9018
V1.007`). It installs the entry stub and VBlank chain. It contains no
dialogue translation yet. It now includes a Latin font, a VDP2 FMV overlay,
42 Cinepak file cues, and a draft English paraphrase of the opening song
in `script.csv`. The frame ranges are estimated and need a listening pass
against the Japanese audio before they can be treated as final subtitles.
The wording is an original paraphrase informed by the English translation at
https://lyricstranslate.com/en/magic-knight-rayeart-yuzurenai-negai-english .

Extract the disc image from the archive, then build and check it:

```sh
tools/trans/trans build tools/trans/examples/rayearth/manifest.toml \
  --image '/path/to/Magic Knight Rayearth (Japan) (4M).cue' -o /tmp/rayearth.eng
tools/trans/trans check /tmp/rayearth.eng \
  '/path/to/Magic Knight Rayearth (Japan) (4M).cue'
```

The US release has readable English in `WINMSG.BIN` and a parallel ISO tree.
Its message table sizes differ from the Japanese release. The US text and
font loader need to be mapped before translating the JP image or a real disc.
The game has 42 `CINEPAK/GAME_*.CPK` files. The MCU arms a separate cue when
the first sector of each file is served. `script.csv` rows use the cue ID and
VBlank frame range from that event. Cue 1 is `GAME_00.CPK` and starts at FAD
93847 in this disc revision.

`tools/trans/rayearth_messages.py JP.cue US.cue --file WINMSG.BIN` pairs the
message tables by index and emits CSV. Its Japanese column is raw glyph-code
hex because the JP font mapping is not decoded yet. `WINMSG.BIN` has 138
entries in both releases. `CLEFMES.BIN` differs by one entry, so that file
requires manual alignment before its text can be used.
