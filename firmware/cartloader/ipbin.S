! IP.BIN for the Kangaroo cart loader: a Saturn system area, 16 sectors once
! padded by mkimage.py. Layout, as in SDK-built discs (Battle Garegga):
!   0x000 header   0x100 security code   0xe00 eight area entries
!   0xf00 sys_init (128 bytes), then code (as in OutRun's IP) that sets the stack and
!   jumps to the first-read file at 0x06004000. Without code after sys_init the
!   BIOS runs off into zeros and stops.
.section .sysid,"a"

hwid:       .ascii "SEGA SEGASATURN "
makerid:    .ascii "SEGA TP KANGAROO"
produm:     .ascii "KGR-CRT01 "
version:    .ascii "V1.000"
reldat:     .ascii "20261109"
devinfo:    .ascii "CD-1/1  "
area:       .ascii "JTUEABLK        "
periph:     .ascii "J               "
title:      .ascii "KANGAROO CART LOADER"
            .fill  92,1,0x20            ! title is 112 bytes at 0x60
            .fill  16,1,0               ! 0xd0 reserved
ipsize:     .long  0x1000
            .long  0
stackm:     .long  0
stacks:     .long  0
firstaddr:  .long  0x06004000
firstsize:  .long  0
            .long  0
            .long  0

            .incbin "../saturn/sega/sys_sec.bin"
            .incbin "../saturn/sega/sys_arej.bin"
            .incbin "../saturn/sega/sys_aret.bin"
            .incbin "../saturn/sega/sys_areu.bin"
            .incbin "../saturn/sega/sys_aree.bin"
            .incbin "../saturn/sega/sys_area.bin"
            .incbin "../saturn/sega/sys_areb.bin"
            .incbin "../saturn/sega/sys_arel.bin"
            .incbin "../saturn/sega/sys_arek.bin"
            .incbin "../saturn/sega/sys_init.bin"
            .word  0xdf01, 0xd002, 0x402b, 0x0009     ! mov.l @(4,pc),r15; mov.l @(8,pc),r0; jmp @r0; nop
            .long  0x06100000                         ! stack
            .long  0x06004000                         ! entry
