/* upload_guard.h: bounded multi-part reassembly for any OpenGP5 upload proxy.
 *
 * Valeton's stock DSP firmware reassembles SnapTone and user-IR uploads into one fixed SRAM buffer. It copies each
 * part into the buffer before it checks the running offset against the block size, so a single over-long part
 * overruns the buffer into the stack. OpenGP5's own firmware does not run those handlers. This helper is for any
 * future OpenGP5 code that reassembles a multi-part upload: it checks the bounds before the copy, not after.
 *
 * Use gp5_reassemble_part for every part. It copies only when the part fits.
 */
#ifndef GP5_UPLOAD_GUARD_H
#define GP5_UPLOAD_GUARD_H

#include <stdint.h>
#include <string.h>

/* Append one part to a reassembly buffer, bounded.
 *
 * buf, cap: the buffer and its size in bytes.
 * off: the running offset. It is advanced by len on success and left unchanged on rejection.
 * part_index, part_count: the part's index and the total part count. An index at or above the count is rejected.
 * src, len: the part's bytes and their count.
 *
 * Returns 1 when the part was copied and off advanced. Returns 0 on any rejection, with nothing copied and off
 * unchanged. Rejections: a null buffer or offset pointer, an index at or above the count, a length larger than the
 * whole buffer, or an offset and length that together pass the buffer size. The length is compared before the copy,
 * and cap - len cannot underflow because len > cap is rejected first, so no part can write past buf + cap.
 */
static inline int gp5_reassemble_part(uint8_t *buf, uint32_t cap, uint32_t *off,
                                      uint32_t part_index, uint32_t part_count,
                                      const uint8_t *src, uint32_t len)
{
    if (buf == 0 || off == 0) return 0;
    if (part_index >= part_count) return 0;
    if (len > cap) return 0;
    if (*off > cap - len) return 0;
    memcpy(buf + *off, src, len);
    *off += len;
    return 1;
}

#endif
