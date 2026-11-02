"""
Minimal STM32H750 machine for running SAROO's MCU app (mcuapp.bin) under
Unicorn, for comparing builds without hardware.

Modelled: ARMv7-M exceptions (Unicorn only reports them), NVIC, SCB,
SysTick, UART4 (+DMA1 stream 0 TX), SDMMC1 (+IDMA) backed by a raw disk
image, TIM6, EXTI1, DMA1 stream 1 (I2S audio pacing), and SAROO's FPGA
register window at 0x60000000 with the Saturn SDRAM window at 0x61000000.

Every peripheral access is recorded in Machine.trace so two builds of the
same source can be compared access by access.
"""
import struct

from unicorn import (Uc, UcError, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS,
                     UC_HOOK_INTR, UC_HOOK_BLOCK, UC_HOOK_MEM_UNMAPPED,
                     UC_PROT_ALL)
from unicorn.arm_const import *

CPU_HZ = 400_000_000

# Exception numbers
NMI, HARDFAULT, MEMMANAGE, BUSFAULT, USAGEFAULT = 2, 3, 4, 5, 6
SVCALL, PENDSV, SYSTICK = 11, 14, 15
IRQ_EXTI1, IRQ_DMA1_S0, IRQ_DMA1_S1 = 7, 11, 12
IRQ_SDMMC1, IRQ_UART4, IRQ_TIM6 = 49, 52, 54

# Unicorn/QEMU exception codes delivered to UC_HOOK_INTR
EXCP_UDEF, EXCP_SWI, EXCP_PREFETCH_ABORT, EXCP_DATA_ABORT = 1, 2, 3, 4
EXCP_EXCEPTION_EXIT = 8
EXCP_NOCP, EXCP_INVSTATE = 17, 18


class EmuStop(Exception):
    pass


class Machine:
    def __init__(self, app_image, sd_image, trace=True, log=print):
        self.log = log
        self.uc = uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M7)

        for base, size in ((0x00000000, 64 << 10),     # ITCM
                           (0x08000000, 128 << 10),    # flash (bootloader)
                           (0x1FF00000, 128 << 10),    # system memory
                           (0x20000000, 128 << 10),    # DTCM
                           (0x24000000, 512 << 10),    # AXI SRAM
                           (0x30000000, 288 << 10),    # SRAM1-3
                           (0x38000000, 64 << 10),     # SRAM4
                           (0x38800000, 4 << 10),      # backup SRAM
                           (0x61000000, 16 << 20)):    # Saturn SDRAM via FPGA
            uc.mem_map(base, size, UC_PROT_ALL)

        uc.mmio_map(0x40000000, 0x20000000, self._periph_read, None,
                    self._periph_write, None)
        uc.mmio_map(0x60000000, 0x01000000, self._fpga_read, None,
                    self._fpga_write, None)
        uc.mmio_map(0xE0000000, 0x00100000, self._scs_read, None,
                    self._scs_write, None)

        self.image = open(app_image, "rb").read()
        uc.mem_write(0, self.image)
        self.sd = bytearray(open(sd_image, "rb").read())
        # Power-cut model: sectors written so far; with sd_cut = N the Nth sector write and
        # every later one are dropped (the card keeps what it had after N-1 sectors).
        self.sd_nwr = 0
        self.sd_cut = None

        self.trace = [] if trace else None
        self.console = bytearray()
        self.cycles = 0
        self.events = []            # (time, seq, callback)
        self.seq = 0
        self.stop_reason = None
        self.want_stop = False

        # NVIC / SCB state
        self.prio = [0] * 256       # per exception number
        self.prio[-3 % 256] = 0
        self.enabled = set()
        self.pending = set()
        self.active = []            # stack of active exception numbers
        self.vtor = 0
        self.aircr = 0
        self.shcsr = 0
        self.ccr = 0x200
        self.cpacr = 0x00F00000
        self.systick = {"ctrl": 0, "load": 0, "start": 0}

        self.regs = {}              # generic peripheral register file
        self.uart_rx = bytearray()
        self.sdmmc = {"sta": 0, "mask": 0, "resp": [0, 0, 0, 0], "rca": 0x1234,
                      "app": False, "cmd": 0}
        self.tim6_event = None
        self.dma1_s1_event = None
        self.fpga = Fpga(self)

        sp, entry = struct.unpack_from("<II", self.image, 0)
        uc.reg_write(UC_ARM_REG_MSP, sp)
        uc.reg_write(UC_ARM_REG_PC, entry)
        self.pc = entry

        uc.hook_add(UC_HOOK_INTR, self._on_intr)
        uc.hook_add(UC_HOOK_BLOCK, self._on_block)
        uc.hook_add(UC_HOOK_MEM_UNMAPPED, self._on_unmapped)

    # ------------------------------------------------------------------ time

    def us(self):
        return self.cycles * 1e6 / CPU_HZ

    def schedule(self, delay_cycles, cb):
        self.seq += 1
        ev = [self.cycles + max(1, int(delay_cycles)), self.seq, cb]
        self.events.append(ev)
        self.events.sort()
        return ev

    def cancel(self, ev):
        if ev in self.events:
            self.events.remove(ev)

    def _run_events(self):
        while self.events and self.events[0][0] <= self.cycles:
            _, _, cb = self.events.pop(0)
            cb()

    def _on_block(self, uc, addr, size, user):
        # Stopping from inside an MMIO callback would abort and replay the
        # access, so devices set want_stop and we stop at the next block.
        self.cycles += max(1, size // 2)
        if self.want_stop:
            self.want_stop = False
            uc.emu_stop()
        elif self.events and self.cycles >= self.events[0][0]:
            uc.emu_stop()
        elif size == 2 and uc.mem_read(addr, 2) == b"\xfe\xe7":
            # "b ." (RTX idle thread): skip ahead to the next event.
            if self.events:
                self.cycles = max(self.cycles, self.events[0][0])
            uc.emu_stop()

    # ------------------------------------------------------------ exceptions

    def pend(self, exc):
        self.pending.add(exc)

    def _group(self, exc):
        if exc == HARDFAULT:
            return -1
        if exc == NMI:
            return -2
        p = self.prio[exc] & 0xF0
        sub_bits = ((self.aircr >> 8) & 7) + 1
        return p & ~((1 << sub_bits) - 1) & 0xFF if sub_bits < 8 else 0

    def _exec_priority(self):
        pri = 256
        for e in self.active:
            pri = min(pri, self._group(e))
        if self.uc.reg_read(UC_ARM_REG_PRIMASK) & 1:
            pri = min(pri, 0)
        basepri = self.uc.reg_read(UC_ARM_REG_BASEPRI) & 0xF0
        if basepri:
            pri = min(pri, basepri)
        return pri

    def _next_pending(self):
        best = None
        for e in self.pending:
            if e >= 16 and e not in self.enabled:
                continue
            g = self._group(e)
            if best is None or (g, e) < (self._group(best), best):
                best = e
        if best is not None and self._group(best) < self._exec_priority():
            return best
        return None

    def _sp_pair(self):
        return (self.uc.reg_read(UC_ARM_REG_MSP), self.uc.reg_read(UC_ARM_REG_PSP))

    def _set_mode(self, ipsr, control, msp, psp):
        uc = self.uc
        uc.reg_write(UC_ARM_REG_IPSR, ipsr)
        uc.reg_write(UC_ARM_REG_CONTROL, control)
        uc.reg_write(UC_ARM_REG_MSP, msp)
        uc.reg_write(UC_ARM_REG_PSP, psp)

    def _enter(self, exc, return_pc):
        uc = self.uc
        msp, psp = self._sp_pair()
        control = uc.reg_read(UC_ARM_REG_CONTROL)
        in_thread = not self.active
        use_psp = in_thread and (control & 2)
        fp = bool(control & 4)
        sp = psp if use_psp else msp

        frame_words = 26 if fp else 8
        sp -= frame_words * 4
        xpsr = uc.reg_read(UC_ARM_REG_XPSR)
        if sp & 4:
            sp -= 4
            xpsr |= 1 << 9
        else:
            xpsr &= ~(1 << 9)
        words = [uc.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1,
                                          UC_ARM_REG_R2, UC_ARM_REG_R3,
                                          UC_ARM_REG_R12, UC_ARM_REG_LR)]
        words += [return_pc & ~1, (xpsr | 0x01000000) & 0xFFFFFE00 | (xpsr & 0x200)]
        if fp:
            words += [uc.reg_read(UC_ARM_REG_S0 + i) for i in range(16)]
            words += [uc.reg_read(UC_ARM_REG_FPSCR), 0]
        uc.mem_write(sp, struct.pack("<%dI" % len(words), *words))

        if use_psp:
            psp = sp
        else:
            msp = sp
        exc_return = 0xFFFFFFE1 if fp else 0xFFFFFFF1
        if in_thread:
            exc_return |= 0x8
            if use_psp:
                exc_return |= 0x4
        self.active.append(exc)
        self.pending.discard(exc)
        self._set_mode(exc, control & ~0x6, msp, psp)
        uc.reg_write(UC_ARM_REG_LR, exc_return)
        handler = struct.unpack("<I", uc.mem_read(self.vtor + exc * 4, 4))[0]
        uc.reg_write(UC_ARM_REG_PC, handler)
        self.pc = handler

    def _exit(self, exc_return):
        uc = self.uc
        if not self.active:
            raise EmuStop("exception return with no active exception")
        self.active.pop()
        msp, psp = self._sp_pair()
        to_thread = bool(exc_return & 0x8)
        use_psp = bool(exc_return & 0x4)
        fp = not (exc_return & 0x10)
        sp = psp if use_psp else msp
        n = 26 if fp else 8
        words = struct.unpack("<%dI" % n, uc.mem_read(sp, n * 4))
        for r, v in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                         UC_ARM_REG_R3, UC_ARM_REG_R12, UC_ARM_REG_LR), words):
            uc.reg_write(r, v)
        pc, xpsr = words[6], words[7]
        if fp:
            for i in range(16):
                uc.reg_write(UC_ARM_REG_S0 + i, words[8 + i])
            uc.reg_write(UC_ARM_REG_FPSCR, words[24])
        sp += n * 4
        if xpsr & (1 << 9):
            sp += 4
        if use_psp:
            psp = sp
        else:
            msp = sp
        control = uc.reg_read(UC_ARM_REG_CONTROL)
        if to_thread:
            control = (control & ~0x2) | (0x2 if use_psp else 0)
        control = (control & ~0x4) | (0x4 if fp else 0)
        ipsr = 0 if to_thread else self.active[-1]
        self._set_mode(ipsr, control, msp, psp)
        uc.reg_write(UC_ARM_REG_XPSR, (xpsr & 0xFFFFFE00) | ipsr)
        uc.reg_write(UC_ARM_REG_PC, pc | 1)
        self.pc = pc | 1

    def _take_pending(self):
        exc = self._next_pending()
        if exc is not None:
            self._enter(exc, self.pc)
            return True
        return False

    def _on_intr(self, uc, intno, user):
        pc = uc.reg_read(UC_ARM_REG_PC)
        if intno == EXCP_SWI:
            self.pc = pc
            self._enter(SVCALL, pc)
        elif intno == EXCP_EXCEPTION_EXIT:
            self._exit(pc | 1)
            self._take_pending()
        else:
            self.stop_reason = "CPU exception %d at %08x (cfsr would be set)" % (intno, pc)
            self.log("!!", self.stop_reason)
            uc.emu_stop()

    def _on_unmapped(self, uc, access, addr, size, value, user):
        self.stop_reason = "unmapped access %08x (type %d) pc %08x" % (
            addr, access, uc.reg_read(UC_ARM_REG_PC))
        self.log("!!", self.stop_reason)
        return False

    # --------------------------------------------------------------- run loop

    def run(self, until_us=None, until=None, max_us=60e6):
        uc = self.uc
        limit = self.cycles + int(max_us * CPU_HZ / 1e6)
        while self.stop_reason is None:
            self._run_events()
            self._take_pending()
            if until and until(self):
                return "condition"
            if until_us is not None and self.us() >= until_us:
                return "time"
            if self.cycles >= limit:
                return "limit"
            pc = self.pc
            try:
                uc.emu_start(pc | 1, 0xFFFFFFFF)
            except UcError as e:
                self.stop_reason = "UcError %s at pc %08x" % (e, uc.reg_read(UC_ARM_REG_PC))
                self.log("!!", self.stop_reason)
                break
            except EmuStop as e:
                self.stop_reason = str(e)
                break
            self.pc = uc.reg_read(UC_ARM_REG_PC)
        return self.stop_reason

    # ------------------------------------------------------------- tracing

    def _t(self, kind, addr, size, value):
        if self.trace is not None:
            self.trace.append((kind, addr, size, value))

    # --------------------------------------------------------- SCS / NVIC

    def _scs_read(self, uc, off, size, user):
        a = 0xE0000000 + off
        v = self._scs_read_reg(a & ~3) >> (8 * (a & 3))
        v &= (1 << (8 * size)) - 1
        return v

    def _scs_read_reg(self, a):
        st = self.systick
        if a == 0xE000E010:
            return st["ctrl"]
        if a == 0xE000E014:
            return st["load"]
        if a == 0xE000E018:
            if not st["ctrl"] & 1:
                return 0
            period = st["load"] + 1
            return (st["load"] - (self.cycles - st["start"]) % period) & 0xFFFFFF
        if a == 0xE000E01C:
            return 0x40000000 | (CPU_HZ // 100 - 1)
        if 0xE000E100 <= a < 0xE000E180:
            n = (a - 0xE000E100) * 8
            return sum(1 << i for i in range(32) if n + i + 16 in self.enabled)
        if 0xE000E180 <= a < 0xE000E200:
            n = (a - 0xE000E180) * 8
            return sum(1 << i for i in range(32) if n + i + 16 in self.enabled)
        if 0xE000E200 <= a < 0xE000E280:
            n = (a - 0xE000E200) * 8
            return sum(1 << i for i in range(32) if n + i + 16 in self.pending)
        if 0xE000E400 <= a < 0xE000E4F0:
            n = a - 0xE000E400 + 16
            return sum(self.prio[n + i] << (8 * i) for i in range(4))
        if a == 0xE000ED00:
            return 0x411FC271                    # CPUID Cortex-M7 r1p1
        if a == 0xE000ED04:
            v = self.active[-1] if self.active else 0
            if PENDSV in self.pending:
                v |= 1 << 28
            if SYSTICK in self.pending:
                v |= 1 << 26
            return v
        if a == 0xE000ED08:
            return self.vtor
        if a == 0xE000ED0C:
            return 0xFA050000 | self.aircr
        if a == 0xE000ED14:
            return self.ccr
        if 0xE000ED18 <= a <= 0xE000ED20:
            n = a - 0xE000ED18 + 4
            return sum(self.prio[n + i] << (8 * i) for i in range(4))
        if a == 0xE000ED24:
            return self.shcsr
        if a == 0xE000ED88:
            return self.cpacr
        if a == 0xE0001004:
            return self.cycles & 0xFFFFFFFF      # DWT CYCCNT
        return self.regs.get(a, 0)

    def _scs_write(self, uc, off, size, value, user):
        a = 0xE0000000 + off
        if size < 4 and (0xE000E400 <= a < 0xE000E4F0 or 0xE000ED18 <= a < 0xE000ED24):
            base = 16 if a < 0xE000ED00 else 4
            first = (a - 0xE000E400) if a < 0xE000ED00 else (a - 0xE000ED18)
            for i in range(size):
                self.prio[base + first + i] = (value >> (8 * i)) & 0xF0
            return
        self._scs_write_reg(a, value)

    def _scs_write_reg(self, a, v):
        st = self.systick
        if a == 0xE000E010:
            st["ctrl"] = v & 7
            st["start"] = self.cycles
            self._systick_arm()
        elif a == 0xE000E014:
            st["load"] = v & 0xFFFFFF
        elif a == 0xE000E018:
            st["start"] = self.cycles
            self._systick_arm()
        elif 0xE000E100 <= a < 0xE000E180:
            n = (a - 0xE000E100) * 8
            self.enabled |= {n + i + 16 for i in range(32) if v >> i & 1}
            self.want_stop = True
        elif 0xE000E180 <= a < 0xE000E200:
            n = (a - 0xE000E180) * 8
            self.enabled -= {n + i + 16 for i in range(32) if v >> i & 1}
        elif 0xE000E200 <= a < 0xE000E280:
            n = (a - 0xE000E200) * 8
            self.pending |= {n + i + 16 for i in range(32) if v >> i & 1}
            self.want_stop = True
        elif 0xE000E280 <= a < 0xE000E300:
            n = (a - 0xE000E280) * 8
            self.pending -= {n + i + 16 for i in range(32) if v >> i & 1}
        elif 0xE000E400 <= a < 0xE000E4F0:
            n = a - 0xE000E400 + 16
            for i in range(4):
                self.prio[n + i] = (v >> (8 * i)) & 0xF0
        elif a == 0xE000ED04:
            if v & (1 << 28):
                self.pending.add(PENDSV)
                self.want_stop = True
            if v & (1 << 27):
                self.pending.discard(PENDSV)
            if v & (1 << 26):
                self.pending.add(SYSTICK)
                self.want_stop = True
            if v & (1 << 25):
                self.pending.discard(SYSTICK)
        elif a == 0xE000ED08:
            self.vtor = v & 0xFFFFFF80
        elif a == 0xE000ED0C:
            if (v >> 16) == 0x05FA:
                self.aircr = v & 0x700
                if v & 4:
                    raise EmuStop("SYSRESETREQ")
        elif a == 0xE000ED14:
            self.ccr = v
        elif 0xE000ED18 <= a <= 0xE000ED20:
            n = a - 0xE000ED18 + 4
            for i in range(4):
                self.prio[n + i] = (v >> (8 * i)) & 0xF0
        elif a == 0xE000ED24:
            self.shcsr = v
        elif a == 0xE000ED88:
            self.cpacr = v
        elif a == 0xE000EF00:
            self.pending.add((v & 0x1FF) + 16)
            self.want_stop = True
        else:
            self.regs[a] = v

    def _systick_arm(self):
        st = self.systick
        if getattr(self, "_st_ev", None):
            self.cancel(self._st_ev)
            self._st_ev = None
        if st["ctrl"] & 1:
            period = st["load"] + 1

            def tick():
                if st["ctrl"] & 2:
                    self.pend(SYSTICK)
                self._st_ev = self.schedule(period, tick)
            self._st_ev = self.schedule(period, tick)

    # ------------------------------------------------------- peripherals

    def _periph_read(self, uc, off, size, user):
        a = 0x40000000 + off
        v = self.periph_read(a & ~3, size, a & 3)
        if size < 4:
            v = (v >> (8 * (a & 3))) & ((1 << (8 * size)) - 1)
        self._t("R", a, size, v)
        return v

    def _periph_write(self, uc, off, size, value, user):
        a = 0x40000000 + off
        self._t("W", a, size, value)
        if size < 4:
            old = self.regs.get(a & ~3, 0)
            sh = 8 * (a & 3)
            mask = ((1 << (8 * size)) - 1) << sh
            value = (old & ~mask) | ((value << sh) & mask)
        self.periph_write(a & ~3, value)

    def periph_read(self, a, size, byte):
        r = self.regs
        if a == 0x58020010:                     # GPIOA IDR: PA15 low = card in
            return 0x0000
        if a == 0x40004C1C:                     # UART4 ISR
            v = 0x80 | 0x40 if not r.get("uart_busy") else 0x80
            if self.uart_rx:
                v |= 0x20
            return v | r.get("uart_isr_tc", 0)
        if a == 0x40004C24:                     # UART4 RDR
            return self.uart_rx.pop(0) if self.uart_rx else 0
        if 0x52007000 <= a < 0x52007400:
            return self.sdmmc_read(a - 0x52007000)
        if a == 0x40001024:                     # TIM6 CNT
            return 0
        if a == 0x40000024:                     # TIM2 CNT: 1 MHz free-running
            return int(self.us()) & 0xFFFFFFFF
        if a == 0x40020000:                     # DMA1 LISR
            return r.get(a, 0)
        if a in (0x58024400, 0x58024400 + 0x10):  # RCC CR / CFGR: report ready
            return 0xFFFFFFFF if a == 0x58024400 else r.get(a, 0)
        return r.get(a, 0)

    def periph_write(self, a, v):
        r = self.regs
        if a == 0x40004C28:                     # UART4 TDR
            self.console.append(v & 0xFF)
            return
        if a == 0x40004C20:                     # UART4 ICR
            if v & 0x40:
                r["uart_isr_tc"] = 0
            return
        if a == 0x40004C08:                     # UART4 CR3
            r[a] = v
            if v & 0x80:
                self._uart_dma_tx()
            return
        if a == 0x40020008:                     # DMA1 LIFCR
            r[0x40020000] = r.get(0x40020000, 0) & ~v
            return
        if a == 0x40020010:                     # DMA1 S0CR
            r[a] = v
            return
        if a == 0x40020028:                     # DMA1 S1CR
            r[a] = v
            self._dma1_s1_update()
            return
        if 0x52007000 <= a < 0x52007400:
            self.sdmmc_write(a - 0x52007000, v)
            return
        if a == 0x40001000:                     # TIM6 CR1
            r[a] = v
            self._tim6_update()
            return
        if a == 0x40001010:                     # TIM6 SR
            r[a] = v
            return
        if a == 0x58000088:                     # EXTI PR1 (CPU)
            r[a] = r.get(a, 0) & ~v
            return
        r[a] = v

    def _uart_dma_tx(self):
        r = self.regs
        cr = r.get(0x40020010, 0)
        if not cr & 1:
            return
        n = r.get(0x40020014, 0)
        src = r.get(0x4002001C, 0)
        if n:
            self.console += self.uc.mem_read(src, n)
        r[0x40020014] = 0
        r[0x40020000] = r.get(0x40020000, 0) | 0x20      # TCIF0
        r["uart_isr_tc"] = 0x40
        if r.get(0x40004C00, 0) & 0x40:                  # CR1.TCIE
            self.schedule(n * CPU_HZ / 100000, lambda: self.pend(IRQ_UART4 + 16))

    def _tim6_update(self):
        r = self.regs
        if self.tim6_event:
            self.cancel(self.tim6_event)
            self.tim6_event = None
        if r.get(0x40001000, 0) & 1:
            psc = r.get(0x40001028, 0) + 1
            arr = r.get(0x4000102C, 0) + 1
            delay = psc * arr * CPU_HZ / 200e6

            def fire():
                self.tim6_event = None
                r[0x40001010] = 1
                if r.get(0x4000100C, 0) & 1:
                    self.pend(IRQ_TIM6 + 16)
                if r.get(0x40001000, 0) & 8:         # one-pulse mode
                    r[0x40001000] &= ~1
                else:
                    self._tim6_update()
            self.tim6_event = self.schedule(delay, fire)

    def _dma1_s1_update(self):
        """I2S audio DMA: double buffer of 2352 bytes at 44.1 kHz stereo."""
        r = self.regs
        if self.dma1_s1_event:
            self.cancel(self.dma1_s1_event)
            self.dma1_s1_event = None
        if r.get(0x40020028, 0) & 1:
            n = r.get(0x4002002C, 588 * 2) or 588 * 2
            period = n / 2 / 44100 * CPU_HZ

            def fire():
                cr = r.get(0x40020028, 0)
                if not cr & 1:
                    self.dma1_s1_event = None
                    return
                r[0x40020028] = cr ^ (1 << 19)          # CT toggles
                r[0x40020000] = r.get(0x40020000, 0) | 0x800  # TCIF1
                if cr & 0x10:
                    self.pend(IRQ_DMA1_S1 + 16)
                self.dma1_s1_event = self.schedule(period, fire)
            self.dma1_s1_event = self.schedule(period, fire)

    # ---------------------------------------------------------------- SD

    def sdmmc_read(self, off):
        s = self.sdmmc
        if off == 0x34:
            return s["sta"]
        if off == 0x3C:
            return s["mask"]
        if off == 0x0C:
            return s["cmd"]
        if 0x14 <= off <= 0x20:
            return s["resp"][(off - 0x14) // 4]
        return self.regs.get(0x52007000 + off, 0)

    def sdmmc_write(self, off, v):
        s = self.sdmmc
        if off == 0x38:                 # ICR
            s["sta"] &= ~v
            return
        if off == 0x3C:                 # MASK
            s["mask"] = v
            self._sd_irq()
            return
        if off == 0x0C:
            s["cmd"] = v
            if v & 0x1000:
                self._sd_command(v & 0x3F, self.regs.get(0x52007008, 0), v)
            return
        self.regs[0x52007000 + off] = v

    def _sd_irq(self):
        s = self.sdmmc
        if s["sta"] & s["mask"]:
            self.pend(IRQ_SDMMC1 + 16)
            self.want_stop = True

    def _sd_command(self, idx, arg, cmdr):
        s = self.sdmmc
        app = s["app"]
        s["app"] = False
        blocks = len(self.sd) // 512
        resp = [0, 0, 0, 0]
        sta = 0
        has_data = bool(cmdr & 0x40)       # CMDTRANS
        waitresp = (cmdr >> 8) & 3

        if idx == 0:
            pass
        elif idx == 8:
            resp[0] = 0x1AA
        elif idx == 55:
            s["app"] = True
            resp[0] = 0x120
        elif idx == 41 and app:
            resp[0] = 0xC0FF8000
        elif idx == 2:
            cid = bytearray(16)
            cid[8:13] = b"DSUME"           # read back reversed as "EMUSD"
            resp = list(struct.unpack("<4I", bytes(cid)))[::-1]
        elif idx == 3:
            resp[0] = s["rca"] << 16
        elif idx == 9:
            csd = bytearray(16)
            csd[15] = 0x40                 # CSD v2
            csd[10] = 0x09                 # READ_BL_LEN = 512
            c_size = blocks // 1024 - 1
            csd[6], csd[7], csd[8] = c_size & 0xFF, (c_size >> 8) & 0xFF, (c_size >> 16) & 0x3F
            resp = list(struct.unpack("<4I", bytes(csd)))[::-1]
        elif idx in (7, 16, 13, 12, 23) or (idx == 6 and app):
            resp[0] = 0x900
        elif idx in (17, 18):
            n = self.regs.get(0x52007028, 512)
            dst = self.regs.get(0x52007058, 0)
            off = arg * 512
            self.uc.mem_write(dst, bytes(self.sd[off:off + n]))
            self._t("SDRD", arg, n, dst)
            resp[0] = 0x900
        elif idx in (24, 25):
            n = self.regs.get(0x52007028, 512)
            src = self.regs.get(0x52007058, 0)
            off = arg * 512
            data = bytes(self.uc.mem_read(src, n))
            for i in range(0, n, 512):
                self.sd_nwr += 1
                if self.sd_cut is not None and self.sd_nwr >= self.sd_cut:
                    break
                self.sd[off + i:off + i + 512] = data[i:i + 512]
            self._t("SDWR", arg, n, src)
            resp[0] = 0x900
        else:
            sta |= 0x4                     # CTIMEOUT
        self._t("SDCMD", idx, 0, arg)

        s["resp"] = resp
        if waitresp == 0:
            sta |= 0x80                    # CMDSENT
        else:
            sta |= 0x40                    # CMDREND
        if has_data:
            sta |= 0x100                   # DATAEND
        s["sta"] = sta

        def done():
            self._sd_irq()
        self.schedule(2000, done)

    # -------------------------------------------------------------- FPGA

    def _fpga_read(self, uc, off, size, user):
        v = self.fpga.read(off, size)
        self._t("FR", 0x60000000 + off, size, v)
        return v

    def _fpga_write(self, uc, off, size, value, user):
        self._t("FW", 0x60000000 + off, size, value)
        self.fpga.write(off, size, value)


class Fpga:
    """MCU side of SAROO's FPGA, following FPGA/SSMaster.v."""

    FIFO_DEPTH = 2048

    def __init__(self, m):
        self.m = m
        self.r = {0x00: 0x5253, 0x02: 0x0106}
        self.stat = 0
        self.ctrl = 0
        self.saturn_cr = [0, 0, 0, 0]
        self.resp = [0, 0, 0, 0]
        self.hirq = 0
        self.hmsk = 0
        self.ss_cmd = 0
        self.ss_arg = 0
        self.in_cmd = False
        self.irq_line = False
        self.fifo = []          # FIFO words, in either direction
        self.fifo_rcnt = 0      # Saturn reads since the MCU last reset it
        self.overflow = 0
        # Backup cart registers (SSMaster.v): 0x30 bit 0 is set by every stored Saturn write to
        # the CS1 window and cleared by an MCU write with bit 0 = 1; 0x32 counts those writes.
        # MCU writes to the card don't set either. The stock bitstream reads 0xffff there.
        self.bk_present = True
        self.bk_dirty = False
        self.bk_cnt = 0
        self.bk_writes = 0      # MCU writes to 0x30

    @property
    def put_mode(self):
        return bool(self.ctrl & 0x200)

    def read(self, off, size):
        if off == 0x08 or off == 0x0A:
            # MCU reads what the Saturn put (PUT direction)
            before = len(self.fifo)
            v = self.fifo.pop(0) if self.fifo else 0
            if before and not self.fifo:
                self.stat |= 4
                self.update_irq()
            return v
        if off == 0x0C:
            n = min(len(self.fifo), self.FIFO_DEPTH)
            used = n & 0x7FF
            full = 0x800 if n >= self.FIFO_DEPTH else 0
            return ((self.fifo_rcnt >> 4) & 0xF000) | full | used
        if off == 0x0E:
            return self.fifo_rcnt & 0xFFFF
        if off == 0x04:
            return self.ctrl
        if off == 0x06:
            return self.stat | (0x1000 if self.in_cmd else 0)
        if off == 0x10:
            return self.ss_cmd
        if off == 0x12:
            return self.ss_arg
        if 0x18 <= off <= 0x1E:
            return self.resp[(off - 0x18) // 2]
        if 0x20 <= off <= 0x26:
            return self.saturn_cr[(off - 0x20) // 2]
        if off == 0x28:
            return self.hirq
        if off == 0x2A:
            return self.hmsk
        if off in (0x30, 0x32) and not self.bk_present:
            return 0xFFFF
        if off == 0x30:
            return int(self.bk_dirty)
        if off == 0x32:
            return self.bk_cnt
        return self.r.get(off, 0)

    def write(self, off, size, v):
        v &= 0xFFFF
        if off == 0x04:
            self.ctrl = v
            if v & 0x100:                               # FIFO reset
                self.fifo = []
        elif off == 0x08:
            if len(self.fifo) >= self.FIFO_DEPTH:
                self.overflow += 1
            else:
                self.fifo.append(v)
        elif off == 0x0E:
            self.fifo_rcnt = 0
        elif off == 0x06:
            self.stat &= ~v
        elif off == 0x10:
            self.ss_cmd = 0                             # MCU write clears it
        elif off == 0x12:
            self.ss_arg = v
        elif 0x20 <= off <= 0x26:
            self.resp[(off - 0x20) // 2] = v
        elif off == 0x28:
            self.hirq |= v
            self.m.want_stop = True
        elif off == 0x2A:
            self.hmsk = v
        elif off == 0x2C:
            self.hirq &= ~v
        elif off == 0x30:
            self.bk_writes += 1
            if v & 1:
                self.bk_dirty = False
        elif off == 0x32:
            pass
        else:
            self.r[off] = v
        self.update_irq()

    def update_irq(self):
        line = bool(self.stat & self.ctrl & 7)
        if line and not self.irq_line:
            m = self.m
            if m.regs.get(0x58000080, 0) & 2:            # EXTI IMR1
                m.regs[0x58000088] = m.regs.get(0x58000088, 0) | 2
                m.pend(IRQ_EXTI1 + 16)
                m.want_stop = True
        self.irq_line = line

    # Saturn side ---------------------------------------------------------

    def saturn_command(self, cr):
        """Saturn writes CR1-CR4 (a CD-block command)."""
        self.saturn_cr = list(cr)
        self.hirq &= ~1                                  # the Saturn clears CMOK first
        self.in_cmd = True
        self.stat |= 1
        self.update_irq()

    def saturn_read_resp(self):
        """Saturn reads CR1-CR4; reading CR4 ends the command window."""
        r = list(self.resp)
        self.in_cmd = False
        return r

    def saturn_clear_hirq(self, bits):
        self.hirq &= ~bits

    def saturn_read_fifo(self, n):
        """Saturn reads up to n words (GET direction)."""
        before = len(self.fifo)
        out, self.fifo = self.fifo[:n], self.fifo[n:]
        self.fifo_rcnt = (self.fifo_rcnt + len(out)) & 0xFFFFF
        after = len(self.fifo)
        if (before and not after) or (before >= 256 > after):
            self.stat |= 4
            self.update_irq()
        return out

    def saturn_write_fifo(self, words):
        """Saturn writes words (PUT direction)."""
        for w in words:
            before = len(self.fifo)
            if before >= self.FIFO_DEPTH:
                self.overflow += 1
                continue
            self.fifo.append(w)
            if before == 1023:
                self.stat |= 4
                self.update_irq()

    def saturn_bk_write(self, k, byte):
        """The Saturn stores a byte in the backup window: card byte k is SDRAM 0x100000 + 2k + 1."""
        self.m.uc.mem_write(0x61100000 + 2 * k + 1, bytes([byte]))
        self.bk_dirty = True
        self.bk_cnt = (self.bk_cnt + 1) & 0xFFFF

    def saturn_ss_cmd(self, cmd, arg=0):
        self.ss_arg = arg
        self.ss_cmd = cmd
        self.stat |= 2
        self.update_irq()
