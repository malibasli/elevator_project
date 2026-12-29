#include "io_panel.h"

static volatile uint8_t stable;                /* kararli durum bitleri (1 = basili) */
static volatile uint8_t events;                /* yeni basis olaylari */
static uint8_t cnt[IOP_BTN_COUNT];             /* farkli ornek sayaci */

static const uint8_t seg_tab[4] = {
    IOP_SEG_A | IOP_SEG_B | IOP_SEG_C | IOP_SEG_D | IOP_SEG_E | IOP_SEG_F,  /* 0 */
    IOP_SEG_B | IOP_SEG_C,                                                  /* 1 */
    IOP_SEG_A | IOP_SEG_B | IOP_SEG_D | IOP_SEG_E | IOP_SEG_G,              /* 2 */
    IOP_SEG_A | IOP_SEG_B | IOP_SEG_C | IOP_SEG_D | IOP_SEG_G               /* 3 */
};

uint8_t IoPanel_SegMask(uint8_t floor)
{
    return (floor < 4u) ? seg_tab[floor] : IOP_SEG_G;   /* gecersiz: tire */
}

void IoPanel_Init(void)
{
    stable = 0; events = 0;
    for (uint8_t i = 0; i < IOP_BTN_COUNT; i++) cnt[i] = 0;
}

/* TIM3 kesmesinden cagrilir: kisa, bekleme yok */
void IoPanel_Tick(uint8_t raw_pressed)
{
    for (uint8_t b = 0; b < IOP_BTN_COUNT; b++) {
        uint8_t m = IOP_BTN_MASK(b);
        if ((raw_pressed & m) == (stable & m)) {
            cnt[b] = 0;                         /* degisiklik yok / gurultu bitti */
        } else if (++cnt[b] >= IOP_DEBOUNCE_TICKS) {
            cnt[b] = 0;
            stable ^= m;                        /* yeni kararli durum */
            if (stable & m) events |= m;        /* sadece basis kenari olay uretir */
        }
    }
}

uint8_t IoPanel_TakeEvents(void)
{
    uint8_t e = events;
    events = 0;
    return e;
}

uint8_t IoPanel_IsPressed(IopButton_t b)
{
    return (stable & IOP_BTN_MASK(b)) ? 1u : 0u;
}
