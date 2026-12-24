# DSP updater variant B recovery (contributed, UNTESTED, brick risk)

> [!WARNING]
> This recovery is **not tested by the project** and carries a **genuine risk of permanently bricking your pedal**.
> Its last step erases and rewrites the DSP updater's own flash. If that write is wrong, interrupted, or aimed at a
> pedal whose layout differs from the one it was built for, the pedal can be left with no working way to update its
> DSP and **no USB recovery**. Getting it back then needs J7 and may not be possible. Do not run this unless J7 is
> wired as a recovery net and you accept that you may brick the pedal.

These scripts recover a GP-5 with the second known DSP-updater variant (variant B), reported in #28. They were
written and tested by piouc on one variant-B pedal. The project has not verified them: no variant-B unit is
available here. Treat them as a reference procedure, not a finished tool.

Variant B faults at the first tick in update mode instead of waiting, so the variant-A tools (`j7_nudge.py save`,
`check`, `nudge`) do not fix it. Its permanent fix rewrites a sector of the DSP updater's own flash. A failed write
there has no USB way back, so wire J7 as a recovery net before any step and keep the pedal plugged in. See
`docs/platform/dsp-updater-fault.md`.

Requires an ST-Link V2 on the DSP header J7, OpenOCD, and this repository's `tools/` folder. Each script checks
SHA-256 fingerprints of the resident and refuses, changing nothing, if they do not match. None holds Valeton code
or data.

## Steps (piouc, #28)

1. Pedal running normally, save a clean dump (run twice, the files must match):

   `python3 tools/j7-variant-b/memdump.py tools out 0:4000:clean_a`

2. Get through one flash over J7 (RAM only; unplugging undoes it), then flash OpenGP5 without unplugging:

   `python3 tools/j7-variant-b/nudge_b.py tools out/clean_a.bin --timeout 60`

   `python3 tools/gp5tool.py flash <an OpenGP5 firmware .bin> --sections all`

3. Permanent fix (rewrites the updater's first sector; keep the pedal plugged in):

   `python3 tools/j7-variant-b/nudge_b.py tools out/clean_a.bin --timeout 15`

   `python3 tools/j7-variant-b/sector_rewrite.py tools out/clean_a.bin 7000 --same --go`   (rehearsal on a spare sector)

   `python3 tools/j7-variant-b/sector_rewrite.py tools out/clean_a.bin 0 --new sector0_new.bin --go`

   `sector0_new.bin` is the first 4 KB of the dump with the word at `0x3c` set to `0x20000869`.
