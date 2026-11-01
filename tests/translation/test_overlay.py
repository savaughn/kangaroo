#!/usr/bin/env python3
"""Run the subtitle renderer on host memory across Saturn palette modes.

The MMIO addresses are replaced with buffers; SH-2 interrupt installation is
excluded. This tests the real draw path without changing production accesses.
Run with: python3 tests/translation/test_overlay.py
"""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'tools/trans/runtime/vblank.c'


def main():
    source = SOURCE.read_text().split('void vblank_install(void)')[0]
    source = source.replace('"../../../firmware/saturn/font_latin.h"',
                            '"' + str(ROOT / 'firmware/saturn/font_latin.h') + '"')
    for address, buffer in [('0x25e60000u', 'fake_vram'),
                            ('0x25f00000u', 'fake_cram'),
                            ('0x25f80000u+off', '((unsigned char *)fake_regs)+off')]:
        source = source.replace(address, buffer)
    harness = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
static unsigned char fake_vram[0x20000];
static unsigned short fake_cram[2048], fake_regs[256];
''' + source + r'''
volatile u32 old_vblank, cue_word_address, overlay_enable=1, subtitle_table_address;

static void check_colors(unsigned mode)
{
    if (mode == 2) {
        assert(fake_cram[2] == 0x80ff && fake_cram[3] == 0xffff);
        assert(fake_cram[4] == 0x8000 && fake_cram[5] == 0);
    } else {
        assert(fake_cram[1] == 0xffff);
        assert(fake_cram[2] == 0x8000);
    }
    assert(memchr(fake_vram, 1, sizeof(fake_vram)));
    assert(memchr(fake_vram, 2, sizeof(fake_vram)));
}

int main(void)
{
    unsigned char table[80] = {0};
    const unsigned modes[] = {2, 0, 0, 1, 2};
    table[3]=1; table[7]=1; table[15]=100;
    memcpy(table+16, "Replay", 7);
    subtitle_table_address=(uintptr_t)table;
    for (unsigned run=0; run<sizeof(modes)/sizeof(modes[0]); run++) {
        unsigned mode=modes[run];
        unsigned ramctl=(mode<<12)|0x300;
        fake_regs[0x0e/2]=ramctl;
        memset(fake_cram, 0x55, sizeof(fake_cram));
        overlay_prepare();
        overlay_frame(1, 0);
        check_colors(mode);
        memset(fake_cram, 0x66, sizeof(fake_cram));
        overlay_frame(1, 1); /* Same line still restores colors. */
        check_colors(mode);
        assert(fake_regs[0x0e/2] == ramctl); /* Never change the game's format. */
        assert(fake_cram[0] == 0x6666 && fake_cram[6] == 0x6666);
        overlay_frame(0, 0);
        assert(!memchr(fake_vram, 1, sizeof(fake_vram)));
        assert(!memchr(fake_vram, 2, sizeof(fake_vram)));
        memset(fake_cram, 0x77, sizeof(fake_cram));
        overlay_frame(0, 0);
        assert(fake_cram[1] == 0x7777 && fake_cram[2] == 0x7777);
    }
    overlay_enable=0;
    overlay_frame(1, 0);
    assert(fake_cram[1] == 0x7777 && fake_cram[2] == 0x7777);
    return 0;
}
'''
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory) / 'overlay.c'
        path.write_text(harness)
        binary = path.with_suffix('')
        subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', str(path),
                        '-o', str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
    print('PASS: replay across all three palette modes, same-line recovery, cleanup, and disabled overlay')


if __name__ == '__main__':
    main()
