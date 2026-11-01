"""Probe: does unicorn take Cortex-M exceptions natively (SVC entry, EXC_RETURN)?"""
import struct
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_HOOK_INTR, UcError
from unicorn.arm_const import *

uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M7)
uc.mem_map(0, 0x10000)
uc.mem_map(0x20000000, 0x10000)

# vectors: SP, reset, ..., SVC (11) -> 0x201
vec = [0x20008000, 0x101] + [0] * 9 + [0x201] + [0] * 4
uc.mem_write(0, struct.pack("<16I", *vec))
# reset @0x100: movs r0,#1 ; svc 0 ; movs r1,#2 ; b .
uc.mem_write(0x100, bytes.fromhex("0120 00df 0221 fee7"))
# svc handler @0x200: movs r0,#0x55 ; bx lr
uc.mem_write(0x200, bytes.fromhex("5520 7047"))

uc.reg_write(UC_ARM_REG_SP, 0x20008000)
uc.reg_write(UC_ARM_REG_MSP, 0x20008000)


def on_intr(uc, intno, user):
    print("hook_intr intno", intno, "pc", hex(uc.reg_read(UC_ARM_REG_PC)))
    uc.emu_stop()


uc.hook_add(UC_HOOK_INTR, on_intr)
try:
    uc.emu_start(0x101, 0x106, count=50)
except UcError as e:
    print("error", e)
print("pc", hex(uc.reg_read(UC_ARM_REG_PC)), "r0", hex(uc.reg_read(UC_ARM_REG_R0)),
      "r1", hex(uc.reg_read(UC_ARM_REG_R1)), "ipsr", uc.reg_read(UC_ARM_REG_IPSR))
