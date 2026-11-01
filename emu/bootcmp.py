import sys
from stm32h7 import Machine
def boot(app, ms):
    m = Machine(app, 'basic.img', trace=True, log=lambda *a: None)
    why = m.run(until_us=ms*1000)
    return m, why
ms = float(sys.argv[1]) if len(sys.argv) > 1 else 1500
res = {}
for name, app in [('keil', '../reference/v0.7/firm_v0.7/SAROO/mcuapp.bin'), ('gcc', '../mcu-gcc/build-v0.7/mcuapp.bin')]:
    m, why = boot(app, ms)
    res[name] = m
    open('out-%s.con' % name, 'wb').write(m.console)
    with open('out-%s.trace' % name, 'w') as f:
        for k, a, s, v in m.trace: f.write('%s %08x %d %08x\n' % (k, a, s, v))
    print(name, why, len(m.trace), 'accesses', len(m.console), 'console bytes')
import hashlib
for name, m in res.items():
    print(name, 'saturn sdram md5', hashlib.md5(bytes(m.uc.mem_read(0x61000000, 0x80000))).hexdigest())
