"""J7 rescue for the second DSP-updater variant (resident table sha 85fbe919...).

In that variant the read fault hits the SysTick handler's own BL (flash 0xd74), which then jumps into 0xfb8 and
HardFaults. This watches the DSP over J7 while a flash runs; when the HardFault shows up it moves the vector table to
RAM (SysTick -> the updater's RAM tick routine, IRQ5..8 -> RAM relays), unwinds the fault into the tick routine with
the thread's r8 restored, and resumes. RAM only: unplugging the pedal undoes everything.

usage: nudge_b.py <tools dir> <clean flash dump> [--timeout S]
"""
import hashlib, shutil, struct, sys, time

sys.path.insert(0, sys.argv[1])
import j7_nudge as j

TABLE_SHA_B = "85fbe919137c41f0781c1a2d6afdc1e6d46ad29df3b714400d026b8c483abe44"
TABLE_WORDS = 56
HELPER = 0x20000868                     # the updater's own "count one tick" routine in RAM
HELPER_SHA = "a45a2088d8c020e3551adf9e5c4c32a6ad56aef1fa6c254231d9dac651b21e62"   # its 12 bytes (SHA-256: no Valeton bytes here)
HELPER_LIT = (0x2000089c, 0x200011d4)  # the routine's literal: the tick counter
BX_LR = HELPER + 10
NEW_TABLE = 0x20002000                  # zero, unused RAM between the resident's data and its stack
STUBS = 0x20002100
IRQ_RELAYS = {21: (0, 0x200007d3), 22: (0, 0x20000745), 23: (4, 0x200007d3), 24: (4, 0x20000745)}
SYSTICK = 15
# the interrupted thread (the only context this knows how to put back)
THREAD_LR = 0x20000327                  # in 0x200002f8, after its first call of the delay at 0x200005d4
THREAD_PC = (0x200005d4, 0x2000060e)
R8_SRC = 0x20001148                     # 0x2000030a: ldrd sl, r8, [r5, #0x64], r5 = 0x200010e0
SL_SRC, SB_SRC = 0x20001144, 0x2000114c
SFI, SFI30_GOOD = 0x40050000, 0x2000b008
DESC = 0x200010e0                       # the resident's flash descriptor (r5 in 0x200002f8)
DESC_SHA = "b7a952fef54ff20b4a695c35d7e5a88f6b8fa51f1f7c6ed5e85f097f485e0e5e"   # its first 16 bytes
ICSR, VTOR, CFSR, HFSR, DHCSR = 0xE000ED04, 0xE000ED08, 0xE000ED28, 0xE000ED2C, 0xE000EDF0


def relay(off, target):
    hw = [0x4903, 0x6848 if off else 0x6808, 0xb108, 0x4a03, 0x4710, 0x4770, 0xbf00, 0xbf00]
    return list(struct.unpack("<6I", struct.pack("<8H", *hw) + struct.pack("<II", 0x20001600, target | 1)))


def new_table(clean):
    t = list(clean[:TABLE_WORDS])
    t[SYSTICK] = HELPER | 1
    for i, (off, target) in IRQ_RELAYS.items():
        t[i] = (STUBS + 0x20 * (i - 21)) | 1
    return t


def rd(ocd, a, n=1): return ocd.read32(a, n)


def recover(ocd, table):
    ocd.cmd("halt 1000")
    regs = {r: ocd.reg(r) for r in ("pc", "msp", "lr", "xPSR", "r4", "r5", "r8", "r9", "r10", "r11")}
    print("halted: " + " ".join(f"{k}={v:#010x}" for k, v in regs.items()))
    bad = []
    if regs["xPSR"] & 0x1ff != 3: bad.append("not in HardFault")
    if not 0x20000040 <= regs["pc"] <= 0x20000046: bad.append("pc not in the HardFault handler")
    msp = regs["msp"]
    hf = rd(ocd, msp, 8)
    if hf[5] != 0xd77 or not 0xfb8 <= hf[6] <= 0xfd8: bad.append(f"fault frame lr {hf[5]:#x} pc {hf[6]:#x}")
    sys_sp = msp + 0x20 + (4 if hf[7] & 0x200 else 0)
    if rd(ocd, sys_sp)[0] != 0xffffffe9: bad.append("SysTick handler's pushed lr not found")
    tf_at = sys_sp + 4
    tf = rd(ocd, tf_at, 8)
    if tf[7] & 0x1ff != 0: bad.append("SysTick didn't interrupt the thread")
    if tf[5] != THREAD_LR or not THREAD_PC[0] <= tf[6] < THREAD_PC[1]:
        bad.append(f"thread lr {tf[5]:#x} pc {tf[6]:#x}: not the known place")
    # the faulty fetch turned 0xfc4 `mov ip, r5` into `mov r4, r5`: r4 must be the flash controller again
    if regs["r5"] != DESC or regs["r4"] not in (DESC, SFI): bad.append(f"r4 {regs['r4']:#x} r5 {regs['r5']:#x}")
    if regs["r10"] != rd(ocd, SL_SRC)[0] or regs["r9"] != rd(ocd, SB_SRC)[0]: bad.append("sl/sb don't match the descriptor")
    if bad:
        print("REFUSING, nothing changed:\n  - " + "\n  - ".join(bad))
        ocd.cmd("resume")
        return False
    if hashlib.sha256(struct.pack("<4I", *rd(ocd, DESC, 4))).hexdigest() != DESC_SHA:
        print("REFUSING, nothing changed: the flash descriptor isn't intact: " + " ".join(f"{x:08x}" for x in rd(ocd, DESC, 4)))
        ocd.cmd("resume")
        return False
    r8 = rd(ocd, R8_SRC)[0]
    # vector table and relays in RAM
    ocd.write32(NEW_TABLE, table)
    for i, (off, target) in IRQ_RELAYS.items(): ocd.write32(STUBS + 0x20 * (i - 21), relay(off, target))
    if rd(ocd, NEW_TABLE, TABLE_WORDS) != table: raise j.Problem("the RAM table didn't read back")
    # a fault frame that returns into SysTick context at the tick routine, then on to the thread
    frame_at = tf_at - 0x20
    ocd.write32(frame_at, [0, 0, 0, 0, 0, 0xffffffe9, HELPER, 0x0100000f])
    ocd.write32(CFSR, [0x01000000]); ocd.write32(HFSR, [0x40000000])
    for cmd in (f"reg r8 {r8:#x}", f"reg r4 {SFI:#x}", f"reg msp {frame_at:#x}", f"reg sp {frame_at:#x}", "reg lr 0xfffffff1",
                f"reg pc {BX_LR:#x}"):
        print("  " + cmd + " -> " + ocd.cmd(cmd).strip()[:80])
    got = {r: ocd.reg(r) for r in ("pc", "msp", "lr", "r8", "r4")}
    if got != {"pc": BX_LR, "msp": frame_at, "lr": 0xfffffff1, "r8": r8, "r4": SFI}:
        print("registers didn't take: " + str({k: hex(v) for k, v in got.items()}) + "; leaving it halted, unplug the pedal")
        return False
    ocd.write32(VTOR, [NEW_TABLE])
    # this pedal's flash reads lose bit 7 of each word with the controller's default read setting (0x20003000);
    # 0x2000b008 reads clean (measured over the whole resident, 3 times)
    ocd.write32(SFI + 0x34, [0x400]); ocd.write32(SFI + 0x30, [SFI30_GOOD])
    t0 = rd(ocd, HELPER_LIT[1])[0]
    ocd.cmd("resume")
    time.sleep(0.5)
    t1 = rd(ocd, HELPER_LIT[1])[0]
    icsr = rd(ocd, ICSR)[0]
    print(f"resumed: ticks {t0} -> {t1}, active exception {icsr & 0x1ff}, r8 put back to {r8:#x}")
    return t1 != t0 and icsr & 0x1ff != 3


def watch_after(ocd, end):
    """After the rescue: log the read setting and any new fault until the time runs out. Changes nothing."""
    last = None
    while time.time() < end:
        try:
            s30, act, halted = rd(ocd, SFI + 0x30)[0], rd(ocd, ICSR)[0] & 0x1ff, rd(ocd, DHCSR)[0] & 0x20000
        except j.Problem as e:
            print("(J7 read failed: %s) the DSP may have restarted" % str(e).splitlines()[0][:80]); return 0
        cur = (s30, act == 3 or bool(halted))
        if cur != last: print(f"{time.strftime('%H:%M:%S')} sfi30 {s30:#010x} fault/halt {cur[1]}"); last = cur
        if cur[1]:
            ocd.cmd("halt 1000")
            print("faulted again: " + " ".join(f"{r}={ocd.reg(r):#010x}" for r in ("pc", "lr", "msp", "xPSR")))
            print("frame: " + " ".join(f"{x:08x}" for x in rd(ocd, ocd.reg("msp"), 8)))
            print("CFSR %#x HFSR %#x" % (rd(ocd, CFSR)[0], rd(ocd, HFSR)[0]))
            return 1
        time.sleep(0.2)
    return 0


def main():
    clean = list(struct.unpack("<4096I", open(sys.argv[2], "rb").read()))
    if hashlib.sha256(struct.pack("<64I", *clean[:64])).hexdigest() != TABLE_SHA_B:
        sys.exit("the clean dump isn't the variant this was made for")
    table = new_table(clean)
    timeout = float(sys.argv[sys.argv.index("--timeout") + 1]) if "--timeout" in sys.argv else 180
    end = time.time() + timeout
    ocd = None
    while time.time() < end:
        try:
            if ocd is None:
                ocd = j.OpenOCD(shutil.which("openocd"), 6666, "st-link")
                print("watching over J7")
            if rd(ocd, VTOR)[0] == NEW_TABLE:
                print("already rescued (VTOR points at the RAM table)"); return 0
            if rd(ocd, DHCSR)[0] & 0x20000 or rd(ocd, ICSR)[0] & 0x1ff == 3:
                # same resident as the dump? (its RAM routine and literal)
                code = struct.pack("<3I", *rd(ocd, HELPER, 3))
                if hashlib.sha256(code).hexdigest() != HELPER_SHA or rd(ocd, HELPER_LIT[0])[0] != HELPER_LIT[1]:
                    print("faulted, but the tick routine isn't the expected one: refusing"); return 1
                if not recover(ocd, table): return 1
                return watch_after(ocd, end)
            time.sleep(0.05)
        except j.Problem as e:
            print("(J7: %s; reconnecting)" % str(e).splitlines()[0][:120])
            try: ocd.close()
            except Exception: pass
            ocd = None
            time.sleep(0.5)
    print("timed out: no HardFault seen"); return 1


if __name__ == "__main__":
    sys.exit(main())
