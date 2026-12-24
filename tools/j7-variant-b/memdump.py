import sys, shutil, struct
sys.path.insert(0, sys.argv[1])
import j7_nudge as j
out = sys.argv[2]; regions = [(int(a,16), int(n,16), name) for a,n,name in (r.split(":") for r in sys.argv[3:])]
ocd = j.OpenOCD(shutil.which("openocd"), 6666, "st-link")
try:
    ocd.cmd("halt 1000")
    for addr, size, name in regions:
        words = []
        for off in range(0, size, 0x400):
            words += ocd.read32(addr + off, 0x100)
        open(f"{out}/{name}.bin", "wb").write(struct.pack(f"<{len(words)}I", *words))
        print(name, hex(addr), len(words)*4, "bytes")
    ocd.cmd("resume")
finally:
    ocd.close()
