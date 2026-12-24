"""Rewrite one 4 KB sector of DSP flash over J7, with the DSP resident's own RAM erase / program routines.

Needs the pedal in update mode with the resident rescued by nudge_b.py (VTOR on the RAM table, flash reads clean).
The DSP is left halted: unplug the pedal afterwards.

usage: sector_rewrite.py <tools dir> <clean resident dump> <sector addr hex> (--same | --new <4 KB file>) [--go]
  --same   read the sector, erase it, program the same bytes back (a rehearsal)
  --new    the sector must read as the clean dump first; then it becomes <file>
  without --go: every check, nothing written
"""
import hashlib, shutil, struct, sys, time

sys.path.insert(0, sys.argv[1])
import j7_nudge as j

TABLE_SHA_B = "85fbe919137c41f0781c1a2d6afdc1e6d46ad29df3b714400d026b8c483abe44"
ERASE, PROGRAM = 0x20000055, 0x2000018d          # the resident's RAM routines (Thumb)
ERASE_SHA = "475807da9de1f5dac2c1bc82caa6c90431ebf88de220f5a37ef1a466a9e2ab6b"     # first 16 bytes at 0x20000054
PROGRAM_SHA = "fff7fcd10819dda011b25d8a319e8b2bb7df4fc5fed2298c0fb4888b7d053442"   # first 16 bytes at 0x2000018c
DESC_SHA = "b7a952fef54ff20b4a695c35d7e5a88f6b8fa51f1f7c6ed5e85f097f485e0e5e"      # the flash descriptor's first 16 bytes at 0x200010e0
SECTOR = 0x1000
# the data buffer sits below the stack (which grows down from STACK) so the routines can't overwrite it
BUF, STACK, ARGS, STUB = 0x20005000, 0x20006E00, 0x20006F00, 0x20006F80
SFI30_OK = 0x1a5eb404
DHCSR = 0xE000EDF0
SFI = 0x40050000


def words(b): return list(struct.unpack(f"<{len(b) // 4}I", b))


def read_sector(ocd, addr): return struct.pack("<1024I", *ocd.read32(addr, 1024))


def call(ocd, fn, arg_words, timeout=10.0):
    """Run fn(&args) in the DSP with interrupts masked; returns r0. The DSP is halted before and after."""
    # a command finished while nobody waited leaves the done flag set; the resident clears it (write 1) after each
    for _ in range(50):
        if ocd.read32(SFI + 0x24)[0] & 1: ocd.write32(SFI + 0x24, [ocd.read32(SFI + 0x24)[0] | 1])
        else: break
        time.sleep(0.01)
    else:
        raise j.Problem("the flash controller's done flag won't clear")
    # as the resident's flash init does before its first command (RAM 0x200002fe): SFI+0x34 = 0x400, SFI+0x10 = 0
    ocd.write32(SFI + 0x34, [0x400]); ocd.write32(SFI + 0x10, [0])
    ocd.write32(ARGS, arg_words)
    ocd.write32(STUB, [0xbf00be00])                       # bkpt #0 ; nop
    for cmd in (f"reg r0 {ARGS:#x}", f"reg lr {STUB | 1:#x}", f"reg pc {fn:#x}", f"reg msp {STACK:#x}",
                f"reg sp {STACK:#x}", "reg primask 1", "reg xPSR 0x01000000"):
        ocd.cmd(cmd)
    ocd.cmd("resume")
    end = time.time() + timeout
    while time.time() < end:
        if ocd.read32(DHCSR)[0] & 0x20000: break
        time.sleep(0.02)
    else:
        ocd.cmd("halt 1000")
        raise j.Problem(f"routine {fn:#x} didn't return within {timeout} s (pc {ocd.reg('pc'):#x})")
    pc = ocd.reg("pc")
    if pc not in (STUB, STUB + 2):
        raise j.Problem(f"routine {fn:#x} stopped at pc {pc:#x}, not the return stub")
    r = ocd.reg("r0")
    return r - (1 << 32) if r & 0x80000000 else r


def main():
    a = sys.argv
    clean = open(a[2], "rb").read()
    if hashlib.sha256(clean[:256]).hexdigest() != TABLE_SHA_B: sys.exit("not the resident this was made for")
    addr = int(a[3], 16)
    if addr % SECTOR: sys.exit("sector address must be 4 KB aligned")
    go = "--go" in a
    ocd = j.OpenOCD(shutil.which("openocd"), 6666, "st-link")
    try:
        # state: rescued resident, clean reads
        if ocd.read32(0xE000ED08)[0] != 0x20002000: raise j.Problem("VTOR isn't on the rescue table: run nudge_b.py first")
        ocd.cmd("halt 1000")
        sha = lambda a: hashlib.sha256(struct.pack("<4I", *ocd.read32(a, 4))).hexdigest()
        if sha(0x20000054) != ERASE_SHA or sha(0x2000018c) != PROGRAM_SHA:
            raise j.Problem("the resident's routines aren't in RAM where expected")
        if sha(0x200010e0) != DESC_SHA:
            raise j.Problem("the resident's flash descriptor isn't intact")
        s30 = ocd.read32(0x40050030)[0]
        if s30 != SFI30_OK: raise j.Problem(f"flash read setting is {s30:#x}, not {SFI30_OK:#x}")
        res = b"".join(struct.pack("<256I", *ocd.read32(o, 256)) for o in range(0, 0x4000, 0x400))
        if res != clean: raise j.Problem("the resident doesn't read back as the clean dump: reads aren't clean")
        print("state ok: rescued resident, reads clean, resident = clean dump")

        old = read_sector(ocd, addr)
        if old != read_sector(ocd, addr): raise j.Problem("two reads of the sector differ")
        if "--same" in a:
            new = old
        elif "--restore" in a:
            new = open(a[a.index("--restore") + 1], "rb").read()
            if len(new) != SECTOR or addr < 0x4000: raise j.Problem("--restore is for a 4 KB file above the resident")
        else:
            new = open(a[a.index("--new") + 1], "rb").read()
            if len(new) != SECTOR: raise j.Problem("the new sector must be 4096 bytes")
            if addr + SECTOR > len(clean) or old != clean[addr:addr + SECTOR]:
                raise j.Problem("the sector doesn't read as the clean dump: refusing")
        diff = [i for i in range(0, SECTOR, 4) if old[i:i + 4] != new[i:i + 4]]
        print(f"sector {addr:#x}: {len(diff)} words change" + (": " + ", ".join(
            f"{addr + i:#x} {old[i:i+4][::-1].hex()}->{new[i:i+4][::-1].hex()}" for i in diff[:8]) if diff else ""))
        if not go:
            print("dry run: nothing written (add --go)"); return 0

        ocd.write32(BUF, words(new))
        if struct.pack("<1024I", *ocd.read32(BUF, 1024)) != new: raise j.Problem("buffer didn't read back")
        # the routine gives up waiting before a sector erase ends (it returns -1 with the erase done): judge by the flash
        r = call(ocd, ERASE, [addr, SECTOR, 1])
        print("erase ->", r)
        end = time.time() + 3
        while read_sector(ocd, addr) != b"\xff" * SECTOR:
            if time.time() > end: raise j.Problem("sector not blank 3 s after the erase")
            time.sleep(0.1)
        time.sleep(1.0)                                   # let the chip finish (sector erase: 400 ms at most)
        if read_sector(ocd, addr) != b"\xff" * SECTOR: raise j.Problem("sector not blank after the wait")
        print("sector blank")
        for off in range(0, SECTOR, 0x100):
            if new[off:off + 0x100] == b"\xff" * 0x100: continue
            if struct.pack("<64I", *ocd.read32(BUF + off, 64)) != new[off:off + 0x100]:
                raise j.Problem(f"buffer at {BUF + off:#x} changed before programming it")
            r = call(ocd, PROGRAM, [addr + off, 0x100, BUF + off])
            got = struct.pack("<64I", *ocd.read32(addr + off, 64))
            if r != 0 or got != new[off:off + 0x100]:
                raise j.Problem(f"program at {addr + off:#x}: r0 {r}, {'matches' if got == new[off:off+0x100] else 'MISMATCH'}")
        got = read_sector(ocd, addr)
        bad = [i for i in range(0, SECTOR, 4) if got[i:i + 4] != new[i:i + 4]]
        print("verify:", "OK" if not bad else f"{len(bad)} words differ, first at {addr + bad[0]:#x}")
        return 0 if not bad else 1
    except j.Problem as e:
        print("STOPPED:", e); return 1
    finally:
        ocd.close()


if __name__ == "__main__":
    sys.exit(main())
