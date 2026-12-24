/* upload_guard.h: bounded reassembly. A canary after the buffer catches any overrun.
 * cc -std=c99 -Wall -I.. upload_guard_test.c && ./a.out */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "upload_guard.h"

static int fails;
#define CHECK(cond, msg) do { if (!(cond)) { fails++; printf("FAIL %s\n", msg); } } while (0)

#define CAP 0xA88u

/* A buffer with a canary word right after it, as the stock layout has the store descriptor right after its buffer. */
static struct { uint8_t buf[CAP]; uint8_t canary[4]; } area;

static void reset(void)
{
    memset(&area, 0, sizeof area);
    memcpy(area.canary, "\xAA\xBB\xCC\xDD", 4);
}

static int canary_intact(void) { return memcmp(area.canary, "\xAA\xBB\xCC\xDD", 4) == 0; }

int main(void)
{
    uint8_t part[0x8000];
    memset(part, 0x5A, sizeof part);
    uint32_t off;

    /* A normal sequence of parts fills the buffer exactly. */
    reset(); off = 0;
    CHECK(gp5_reassemble_part(area.buf, CAP, &off, 0, 4, part, 0x400), "part 0 accepted");
    CHECK(gp5_reassemble_part(area.buf, CAP, &off, 1, 4, part, 0x400), "part 1 accepted");
    CHECK(gp5_reassemble_part(area.buf, CAP, &off, 2, 4, part, 0x288), "part 2 accepted");
    CHECK(off == CAP, "offset reached the block size");
    CHECK(canary_intact(), "canary intact after a full fill");

    /* An exact fit in one part is accepted. */
    reset(); off = 0;
    CHECK(gp5_reassemble_part(area.buf, CAP, &off, 0, 1, part, CAP), "exact-fit part accepted");
    CHECK(off == CAP && canary_intact(), "offset exact, canary intact");

    /* A single part longer than the whole buffer is rejected, nothing copied. */
    reset(); off = 0;
    CHECK(!gp5_reassemble_part(area.buf, CAP, &off, 0, 1, part, 0x7FFF), "over-long part rejected");
    CHECK(off == 0 && canary_intact(), "offset unchanged, canary intact after over-long part");

    /* A part that fits alone but passes the buffer at the current offset is rejected. */
    reset(); off = CAP - 0x10u;
    CHECK(!gp5_reassemble_part(area.buf, CAP, &off, 0, 1, part, 0x20), "part past the end rejected");
    CHECK(off == CAP - 0x10u && canary_intact(), "offset unchanged, canary intact after past-the-end part");

    /* The stock bug in miniature: a near-full buffer and a large part. The check runs before the copy. */
    reset(); off = CAP - 4u;
    CHECK(!gp5_reassemble_part(area.buf, CAP, &off, 0, 6, part, 0x4000), "stock-style overrun rejected");
    CHECK(canary_intact(), "canary intact: no overrun into the descriptor");

    /* An index at or above the count is rejected. */
    reset(); off = 0;
    CHECK(!gp5_reassemble_part(area.buf, CAP, &off, 6, 6, part, 0x10), "index == count rejected");
    CHECK(!gp5_reassemble_part(area.buf, CAP, &off, 7, 6, part, 0x10), "index > count rejected");
    CHECK(off == 0, "offset unchanged after a bad index");

    /* A zero-length part is accepted and does not move the offset. */
    reset(); off = 0x40;
    CHECK(gp5_reassemble_part(area.buf, CAP, &off, 0, 4, part, 0), "zero-length part accepted");
    CHECK(off == 0x40 && canary_intact(), "offset unchanged by a zero-length part");

    printf(fails ? "%d FAILED\n" : "ALL OK\n", fails);
    return fails != 0;
}
