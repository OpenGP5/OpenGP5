/* Bluetooth sending, on the computer: the chain of packets per connection event (tx_service) against a simulated
 * core, and the request for a shorter connection interval (param_ask).
 *   cc -std=gnu99 -w -I platform/nds32/test/usb_include -I platform/nds32 platform/nds32/test/bt_speed_test.c -o t && ./t
 * The core model: each event it starts at the CS's pointer and sends descriptors along the next pointers (up to `per`
 * a time); the central acknowledges each unless told to drop it; an acknowledged one is marked done; after a chain's
 * last one it clears the CS's pointer. Checks every packet arrives once, in order, and unacknowledged ones are sent
 * again. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint32_t regs[0x20000];                   /* 0x40000000..0x4007FFFF */
static uint8_t em[0x2000] __attribute__((aligned(4)));
static uintptr_t host(uintptr_t a) { return a >= 0x40000000u && a < 0x40080000u ? (uintptr_t)regs + (a - 0x40000000u) : a; }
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

static int got[1000], ngot, fails;
static unsigned retx, most;
static void is(const char *what, long a, long b) { if (a != b) { printf("FAIL %s: %ld, expected %ld\n", what, a, b); fails++; } }

static unsigned event(unsigned per, int drop_every)   /* one connection event; returns data packets sent */
{
    static unsigned cnt;
    unsigned p = EM16(CS_CONN + C_TXDESC), n = 0, data = 0;
    while (p && n < per) {
        unsigned hdr = EM16(p + 2), len = hdr >> 8;
        int ack = !(drop_every && (++cnt % drop_every) == 0);
        if (len) data++;
        if (!ack) { retx++; break; }                        /* not acknowledged: sent again next event */
        if (len) got[ngot++] = EM8(EM16(p + 4));
        EM16(p) |= 0x8000u;
        if (!(EM16(p) & 0x7FFFu)) { EM16(CS_CONN + C_TXDESC) = 0; break; }
        p = EM16(p) & 0x7FFFu; EM16(CS_CONN + C_TXDESC) = (uint16_t)p;
        n++;
    }
    return data;
}

static void reset(void)
{
    unsigned k;
    memset(em, 0, sizeof em); ngot = 0; retx = 0; most = 0; ble.tx_drop = 0;
    for (k = 0; k < TXF; k++) { EM16(TXD(TXD_DATA + k) + 4) = (uint16_t)TXDBUF(k); EM16(TXD(TXD_DATA + k)) = 0x8000; }
    for (k = TXD_EMPTY; k < TXD_EMPTY + 2u; k++) EM16(TXD(k)) = 0x8000;
    tx_reset();
}

/* packets: how many; per: how many the central takes in an event; feed: how many the main loop queues per event;
 * early: tx_service also before the event (gp5_bt_irq) */
static unsigned run(const char *name, unsigned packets, unsigned per, int drop_every, unsigned feed, int early)
{
    unsigned sent = 0, k, ev, d;
    reset();
    for (ev = 0; ev < 10000u && ngot < (int)packets; ev++) {
        for (k = 0; k < feed && sent < packets && txq_n < TXQ; k++) { uint8_t b = (uint8_t)sent; send(2, &b, 1); sent++; }
        if (early) tx_service();
        d = event(per, drop_every); if (d > most) most = d;
        tx_service();
    }
    int ok = ngot == (int)packets;
    for (k = 0; ok && k < packets; k++) if (got[k] != (int)(k & 0xFF)) ok = 0;
    printf("%-46s %s: %d of %u in %u events, at most %u a event, %u sent again\n", name, ok ? "ok" : "FAIL", ngot, packets, ev, most, retx);
    if (!ok || ble.tx_drop) fails++;
    return ev;
}

int main(void)
{
    unsigned a, b;
    run("one per event", 200, 1, 0, 1, 0);
    a = run("central takes 8, all acknowledged", 300, 8, 0, 8, 0);
    is("6 a event", most, TXF);
    is("300 packets in 50 events (and the first, empty)", a, 300 / TXF + 1);
    run("central takes 8, every 3rd dropped", 300, 8, 3, 6, 0);
    run("central takes 8, every 2nd dropped", 300, 8, 2, 2, 0);
    run("central takes 4, every 5th dropped", 300, 4, 5, 3, 0);
    run("trickle, every 5th dropped", 200, 4, 5, 1, 0);
    /* a reply queued between events: with tx_service before the event it goes out in the next one */
    a = run("one reply a event, sent at the event's end", 50, 8, 0, 1, 0);
    b = run("one reply a event, also sent before the event", 50, 8, 0, 1, 1);
    is("a reply leaves one event earlier", (long)a - (long)b, 1);
    run("central takes 8, every 3rd dropped, before", 300, 8, 3, 6, 1);
    is("buffers below the receive buffers", TXDBUF(TXF) <= RXBUF(0), 1);
    is("descriptors below the receive descriptors", TXD(TXD_EMPTY + 2u) <= RXD(0), 1);
    is("buffers after the small ones", TXDBUF(0) >= TXBUF(4), 1);

    /* the interval request */
    reset();
    ble.state = BLE_CONNECTED; ble.connects = 1; ble.midi_notify = 1; cn.interval = 72; cn.timeout = 500; cn.asked = 0;
    param_ask(1000);
    is("asked", txq_n, 1);
    {   const uint8_t want[] = { 12, 0, 5, 0, 0x12, 1, 8, 0, 6, 0, 12, 0, 0, 0, 0xF4, 1 };
        is("request length", txq[txq_head].len, sizeof want);
        is("request bytes", memcmp(txq[txq_head].data, want, sizeof want), 0); }
    param_ask(2000);   is("not again within 5 s", txq_n, 1);
    param_ask(6001);   is("again after 5 s", txq_n, 2);
    param_ask(12000);  is("a third time", txq_n, 3);
    param_ask(20000);  is("not a fourth time", txq_n, 3);
    tx_reset(); cn.asked = 0; cn.interval = 24;
    param_ask(30000);  is("not at 15 ms", txq_n, 0);
    cn.interval = 72; ble.midi_notify = 0;
    param_ask(40000);  is("not before notifications are on", txq_n, 0);
    ble.midi_notify = 1; cn.upd = 1;
    param_ask(50000);  is("not while an update is pending", txq_n, 0);
    cn.upd = 0;
    param_ask(60000);  is("asked once that is over", txq_n, 1);
    {   const uint8_t rsp[] = { 6, 0, 5, 0, 0x13, 1, 2, 0, 1, 0 };
        l2cap(rsp, sizeof rsp); is("refusal counted", ble.param_rej, 1); is("no answer to a response", txq_n, 1); }

    printf(fails ? "%d FAILED\n" : "ok: Bluetooth sending\n", fails);
    return fails != 0;
}
