import struct
from unicorn import *
from unicorn.arm_const import *
uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M7)
uc.mem_map(0, 0x10000); uc.mem_map(0x20000000, 0x10000)
vec = [0x20008000, 0x101] + [0]*9 + [0x201] + [0]*4
uc.mem_write(0, struct.pack("<16I", *vec))
uc.mem_write(0x100, bytes.fromhex("0120 00df 0221 fee7"))
uc.mem_write(0x200, bytes.fromhex("5520 7047"))
uc.reg_write(UC_ARM_REG_MSP, 0x20008000)
def on_intr(uc, intno, user):
    pc = uc.reg_read(UC_ARM_REG_PC)
    print("intr", intno, hex(pc), "ipsr", uc.reg_read(UC_ARM_REG_IPSR))
    if intno == 2:
        sp = uc.reg_read(UC_ARM_REG_SP) - 32
        regs = [uc.reg_read(r) for r in (UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3,UC_ARM_REG_R12,UC_ARM_REG_LR)]
        uc.mem_write(sp, struct.pack("<8I", *regs, pc|0, uc.reg_read(UC_ARM_REG_XPSR)|0x01000000))
        uc.reg_write(UC_ARM_REG_SP, sp)
        uc.reg_write(UC_ARM_REG_LR, 0xFFFFFFF9)
        uc.reg_write(UC_ARM_REG_IPSR, 11)
        uc.reg_write(UC_ARM_REG_PC, 0x201)
    else:
        uc.emu_stop()
def on_unmapped(uc, access, addr, size, value, user):
    print("unmapped", access, hex(addr)); return False
uc.hook_add(UC_HOOK_INTR, on_intr)
uc.hook_add(UC_HOOK_MEM_UNMAPPED, on_unmapped)
try: uc.emu_start(0x101, 0x106, count=50)
except UcError as e: print("error", e)
print("pc", hex(uc.reg_read(UC_ARM_REG_PC)), "r0", hex(uc.reg_read(UC_ARM_REG_R0)), "r1", hex(uc.reg_read(UC_ARM_REG_R1)), "ipsr", uc.reg_read(UC_ARM_REG_IPSR), "sp", hex(uc.reg_read(UC_ARM_REG_SP)))
