/* Bluetooth channel map and connection updates whose instant is on time, inside skipped events, or past, on the
 * computer. The registers and the exchange memory are arrays; the native clock is set by the test.
 *   cc -std=gnu99 -w -I platform/nds32/test/usb_include -I platform/nds32 platform/nds32/test/bt_instant_test.c -o t && ./t */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint32_t regs[0x20000], now_slot;         /* 0x40000000..0x4007FFFF; the native clock, slots */
static uint8_t em[0x2000] __attribute__((aligned(4)));
static uintptr_t host(uintptr_t a)
{
    if (a < 0x40000000u || a >= 0x40080000u) return a;
    if (a == 0x4000801Cu) regs[0x801C / 4] = now_slot * 2u;     /* the clock sample is ready at once */
    return (uintptr_t)regs + (a - 0x40000000u);
}
#define R32(a) (*(volatile uint32_t *)host(a))
#define R16(a) (*(volatile uint16_t *)host(a))
#define R8(a)  (*(volatile uint8_t *)host(a))
#define EM ((uintptr_t)em)

uint32_t gp5_test_cycles;
volatile uint32_t gp5_link_t_in, gp5_link_t_out;
int radio_start(void) { return 0; }
uint16_t rf_rd(unsigned n) { (void)n; return 0; }
void rf_wr(unsigned n, uint16_t v) { (void)n; (void)v; }
void gp5_irq_enable(unsigned l) { (void)l; }
void gp5_irq_priority(unsigned l, unsigned p) { (void)l; (void)p; }
void gp5_irq_global(int on) { (void)on; }
unsigned gp5_irq_global_state(void) { return 1; }
uint32_t gp5_ms(void) { return 0; }
void gp5_log(const char *fmt, ...) { (void)fmt; }
#include "bt/ble.c"

#define IV    24u                                /* 15 ms */
#define NEWIV 48u                                /* 30 ms */
#define WSIZE 2u
#define WOFF  5u
#define BASE  100000u                            /* the anchor of event `evt` */
static const uint8_t ALL[5] = { 0xFF, 0xFF, 0xFF, 0xFF, 0x1F }, HALF[5] = { 0xFF, 0xFF, 0x0F, 0, 0 };
static int fails, checks;
static void is(const char *what, long got, long want)
{
    checks++;
    if (got != want) { printf("FAIL %s: %ld, expected %ld\n", what, got, want); fails++; }
}

static void connect(uint16_t evt)                /* connected; event evt is ending, its anchor is BASE */
{
    memset(em, 0, sizeof em); memset(regs, 0, sizeof regs); memset(&cn, 0, sizeof cn); memset(&ble, 0, sizeof ble);
    memset(&ev, 0, sizeof ev);
    cn.base = BASE; cn.fine = 300; cn.interval = IV; cn.timeout = 500; cn.ppm = 100; cn.evt = evt; cn.ever_rx = 1; cn.hop = 7;
    EM16(CS_CONN + C_HOP) = 0x8000u | 7u << 8;
    set_map(ALL);
    ble.state = BLE_CONNECTED;
}
static void map_ind(uint16_t at)
{
    uint8_t p[8] = { 0x01, HALF[0], HALF[1], HALF[2], HALF[3], HALF[4], (uint8_t)at, (uint8_t)(at >> 8) };
    ll_ctrl(p, sizeof p);
}
static void upd_ind(uint16_t at)
{
    uint8_t p[12] = { 0x00, WSIZE, WOFF, 0, NEWIV / 2u, 0, 0, 0, 0xF4, 1, (uint8_t)at, (uint8_t)(at >> 8) };
    ll_ctrl(p, sizeof p);
}
/* ends the event with `late` further events already over; returns how many events the counter moved on */
static unsigned end_event(unsigned late)
{
    uint16_t was = cn.evt;
    now_slot = BASE + 2u + late * IV;
    conn_after_event(1);
    return (uint16_t)(cn.evt - was);
}
static int half_map(void) { return EM16(CS_CONN + C_CHMAP0) == 0xFFFF && EM16(CS_CONN + C_CHMAP1) == 0x000F && EM16(CS_CONN + C_CHMAP2) >> 8 == 20u; }

/* the instant is `in` events after event evt; `late` events are skipped before the next one is scheduled */
static void one(uint16_t evt, unsigned in, unsigned late)
{
    char n[80];
    unsigned moved;
    long want;
    uint16_t at = (uint16_t)(evt + in);
    snprintf(n, sizeof n, "map: event %u, instant +%u, %u late", evt, in, late);
    connect(evt); map_ind(at); moved = end_event(late);
    is(n, ble.state, BLE_CONNECTED);
    is(n, half_map(), moved >= in); is(n, cn.map_upd, moved < in);
    is(n, (long)(cn.base - BASE), (long)(moved * IV)); is(n, cn.fine, 300);
    is(n, EM16(CS_CONN + C_HOP) & 0x3F, (moved - 1u) * 7u % 37u); is(n, EM16(CS_CONN + C_EVTCNT), cn.evt);
    is(n, slot_diff(ev.slot, now_slot) >= 2, 1);

    snprintf(n, sizeof n, "interval: event %u, instant +%u, %u late", evt, in, late);
    connect(evt); upd_ind(at); moved = end_event(late);
    want = moved < in ? (long)(moved * IV) : (long)(in * IV + WSIZE + 2u * WOFF + (moved - in) * NEWIV);
    is(n, ble.state, BLE_CONNECTED);
    is(n, cn.interval, moved < in ? IV : NEWIV); is(n, cn.upd, moved < in); is(n, ble.updates, moved >= in);
    is(n, (long)(cn.base - BASE), want); is(n, cn.fine, 300);
    is(n, cn.tw_us, moved < in ? 0 : WSIZE * 1250u + 2u * REQ_MARGIN);
    is(n, EM16(CS_CONN + C_HOP) & 0x3F, (moved - 1u) * 7u % 37u); is(n, EM16(CS_CONN + C_EVTCNT), cn.evt);
    is(n, slot_diff(ev.slot, now_slot) >= 2, 1);
}

int main(void)
{
    static const uint16_t from[] = { 100, 32760, 65530, 65534, 65535 };
    unsigned f, in, late;
    for (f = 0; f < sizeof from / sizeof from[0]; f++)
        for (in = 1; in <= 8u; in++) for (late = 0; late <= 12u; late++) one(from[f], in, late);

    /* a window: the central's transmit window, the margin, the drift since the last sync, however many were skipped */
    connect(100); upd_ind(103); end_event(5);
    is("window after a skipped interval update", EM16(CS_CONN + C_RXWIN),
       WSIZE * 1250u + 2u * REQ_MARGIN + ble_cfg.win + 2u * drift_us((cn.since_sync + 1u) * NEWIV));
    connect(100); upd_ind(101); end_event(0);
    is("window after an interval update on time", EM16(CS_CONN + C_RXWIN),
       WSIZE * 1250u + 2u * REQ_MARGIN + ble_cfg.win + 2u * drift_us(2u * IV + WSIZE + 2u * WOFF));

    /* both in one skip, in either order and at one instant */
    for (f = 0; f < 3u; f++) {
        connect(65533); map_ind((uint16_t)(65535u + f)); upd_ind(0); end_event(8);
        is("both: map", half_map(), 1); is("both: interval", cn.interval, NEWIV);
        is("both: anchor", (long)(cn.base - BASE), (long)(3u * IV + WSIZE + 2u * WOFF + ((uint16_t)(cn.evt - 65533u) - 3u) * NEWIV));
    }

    /* received after the instant */
    connect(5); map_ind(65535); end_event(0);
    is("map, instant past", half_map(), 1); is("map, instant past: connected", ble.state, BLE_CONNECTED);
    connect(5); upd_ind(65535); end_event(0);
    is("interval, instant past: ended", ble.state, BLE_ADVERTISING); is("interval, instant past: reason", ble.last_reason, 0x28);

    if (fails) printf("%d of %d FAILED\n", fails, checks); else printf("ok: %d checks\n", checks);
    return fails != 0;
}
