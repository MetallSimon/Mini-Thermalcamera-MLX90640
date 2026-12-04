/* Settings stored in the last 1 KB page of the internal flash (0x0800FC00) */
#include "settings.h"
#include "regs.h"

#define SET_ADDR  0x0800FC00u
#define SET_MAGIC 0x7C01
#define FMC_KEY   REG(0x40022004)
#define FMC_STAT  REG(0x4002200C)
#define FMC_CTL   REG(0x40022010)
#define FMC_ADDR  REG(0x40022014)

settings_t g_set;

static uint16_t checksum(const settings_t *s)
{
    const uint8_t *p = (const uint8_t *)s;
    uint16_t c = 0x1234;
    for (unsigned i = 0; i < sizeof(settings_t) - 2; i++) c = (uint16_t)((c << 1 | c >> 15) ^ p[i]);
    return c;
}

void settings_load(void)
{
    const settings_t *f = (const settings_t *)SET_ADDR;
    if (f->magic == SET_MAGIC && f->sum == checksum(f) && f->palette < 4 && f->refresh >= 2 && f->refresh <= 4) {
        g_set = *f;
        if (g_set.bat_div < 1000 || g_set.bat_div > 3000) g_set.bat_div = 1300;
        return;
    }
    g_set = (settings_t){ .magic = SET_MAGIC, .palette = 0, .range_auto = 1, .range_min = 15, .range_max = 40,
                          .emis = 95, .refresh = 3, .markers = 1, .bat_div = 1300 };
}

static void wait_busy(void) { while (FMC_STAT & 1u) {} }

void settings_save(void)
{
    const settings_t *f = (const settings_t *)SET_ADDR;
    g_set.magic = SET_MAGIC;
    g_set.sum = checksum(&g_set);
    const uint16_t *src = (const uint16_t *)&g_set, *old = (const uint16_t *)f;
    int same = 1;
    for (unsigned i = 0; i < sizeof(settings_t) / 2; i++) if (src[i] != old[i]) same = 0;
    if (same) return;

    FMC_KEY = 0x45670123u; FMC_KEY = 0xCDEF89ABu;      /* unlock */
    wait_busy();
    FMC_STAT = 0x34;                                    /* clear flags */
    FMC_CTL = 1u << 1;                                  /* page erase */
    FMC_ADDR = SET_ADDR;
    FMC_CTL |= 1u << 6;                                 /* start */
    wait_busy();
    FMC_CTL = 1u << 0;                                  /* program */
    volatile uint16_t *dst = (volatile uint16_t *)SET_ADDR;
    for (unsigned i = 0; i < sizeof(settings_t) / 2; i++) { dst[i] = src[i]; wait_busy(); }
    FMC_CTL = 1u << 7;                                  /* lock */
}
