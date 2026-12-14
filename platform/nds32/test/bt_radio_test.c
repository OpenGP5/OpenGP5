/* Bluetooth's radio set-up, on the computer: which crystal trim is used, and the values the modem and the radio are
 * left with. The registers are an array; the radio's calibration is not simulated.
 *   cc -std=gnu99 -I platform/nds32/test/usb_include -I platform/nds32 platform/nds32/test/bt_radio_test.c -o t && ./t */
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
void gp5_irq_enable(unsigned l) { (void)l; }
void gp5_irq_priority(unsigned l, unsigned p) { (void)l; (void)p; }
void gp5_irq_global(int on) { (void)on; }
unsigned gp5_irq_global_state(void) { return 1; }
uint32_t gp5_ms(void) { return 0; }
void gp5_log(const char *fmt, ...) { (void)fmt; }

#define radio_start real_radio_start
#include "bt/radio.c"
#undef radio_start
int radio_start(void) { work_init(); digital_outputs(); rf_set(0x200, 0x7F); return 0; }   /* its last steps */
#undef N
#include "bt/ble.c"

static int fails;
static void is(const char *what, uint32_t got, uint32_t want)
{
    if (got != want) { printf("FAIL %s: %X, expected %X\n", what, (unsigned)got, (unsigned)want); fails++; }
}

static void pick(const char *name, const char *flash, uint32_t chip, int own, uint8_t trim, uint8_t drive)
{
    struct ble_crystal c;
    is(name, (uint32_t)ble_crystal_pick(&c, (const uint8_t *)flash, chip), (uint32_t)own);
    is(name, c.trim, trim); is(name, c.drive, drive);
}

int main(void)
{
    pick("nothing in flash", "\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF", 0x01, 0, 0x16, 0);
    pick("nothing in flash, chip FF", "\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF", 0x123400FF, 0, 0x1A, 0xF);
    pick("chip 01FF is not chip FF", "\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF", 0x01FF, 0, 0x16, 0);
    pick("the unit's own trim", "MVBT\x0B\x13\x00\x00", 0x01, 1, 0x0B, 0);
    pick("the unit's own trim, chip FF", "MVBT\x0B\x13\x00\x00", 0xFF, 1, 0x0B, 0xF);
    pick("lowest trim", "MVBT\x05\x13\x00\x00", 0x01, 1, 0x05, 0);
    pick("highest trim", "MVBT\x1D\x13\x00\x00", 0x01, 1, 0x1D, 0);
    pick("trim too low", "MVBT\x04\x13\x00\x00", 0x01, 0, 0x16, 0);
    pick("trim too high", "MVBT\x1E\x13\x00\x00", 0x01, 0, 0x16, 0);
    pick("marker incomplete", "MVBX\x0B\x13\x00\x00", 0x01, 0, 0x16, 0);

    ble_crystal.trim = 0x0B; ble_crystal.drive = 0;
    R32(0x40021070u) = 0xABCDD7FFu;
    system_on();
    is("trim register, drive kept", R32(0x40021070u), 0xABCDD400u | 0x0Bu | 0x0Bu << 5);
    ble_crystal.trim = 0x1A; ble_crystal.drive = 0xF;
    R32(0x40021070u) = 0xABCDC000u;
    system_on();
    is("trim register, drive set", R32(0x40021070u), 0xABCDFC00u | 0x1Au | 0x1Au << 5);

    is("set-up", (uint32_t)rf_setup(), 0);
    is("modem 840", R32(MDM_B + 0x840), 0x40B0);
    is("modem 844", R32(MDM_B + 0x844), 0x37);
    is("gain control 38", R32(MDM_C + 0x38), 0x0F);
    is("gain control 3C", R32(MDM_C + 0x3C), 0x2A);
    is("gain control 40", R32(MDM_C + 0x40), 0x48);
    is("gain control 04", R32(MDM_C + 0x04), 0x1868);
    is("gain control 08", R32(MDM_C + 0x08), 0x3949);
    is("radio 32", rf_rd(0x32), 0x13);
    is("transmit power, 0 dBm", TXPWR, 19);
    printf(fails ? "%d FAILED\n" : "ok: Bluetooth radio set-up\n", fails);
    return fails != 0;
}
