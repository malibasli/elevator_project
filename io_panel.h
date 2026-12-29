#ifndef IO_PANEL_H
#define IO_PANEL_H

#include <stdint.h>

/* POLARITE NOTU:
 * Varsayim: ORTAK KATOT 7-segment + INVERTING 74HC tampon (74HC240 / 74HC04).
 *   MCU pini LOW -> tampon cikisi HIGH -> segment / LED YANAR.
 * Donanim degisirse (non-inverting tampon, ortak anot) SADECE bu satir degisir:
 *   inverting + ortak katot      -> 0
 *   non-inverting + ortak katot  -> 1
 *   inverting + ortak anot       -> 1
 *   non-inverting + ortak anot   -> 0 */
#define IOP_ON_LEVEL_HIGH   0

#define IOP_DEBOUNCE_TICKS  3u    /* 3 x 10 ms = 30 ms kararli olmali */

/* Mantiksal segment maskesi (1 = yanik), polariteden bagimsiz */
#define IOP_SEG_A  0x01u
#define IOP_SEG_B  0x02u
#define IOP_SEG_C  0x04u
#define IOP_SEG_D  0x08u
#define IOP_SEG_E  0x10u
#define IOP_SEG_F  0x20u
#define IOP_SEG_G  0x40u

/* LED maskesi (1 = yanik) */
#define IOP_LED_UP     0x01u
#define IOP_LED_DOWN   0x02u
#define IOP_LED_DOOR   0x04u
#define IOP_LED_ALARM  0x08u

typedef enum {
    IOP_BTN_UP = 0,      /* PB1: bir ust kata cagri */
    IOP_BTN_DOWN,        /* PB5: bir alt kata cagri */
    IOP_BTN_ESTOP,       /* PB0: acil stop */
    IOP_BTN_COUNT
} IopButton_t;

#define IOP_BTN_MASK(b)  ((uint8_t)(1u << (b)))

uint8_t IoPanel_SegMask(uint8_t floor);        /* 0-3 -> a-g maskesi, gecersiz -> '-' */
void    IoPanel_Init(void);                    /* debounce durumunu sifirla */
void    IoPanel_Tick(uint8_t raw_pressed);     /* 10 ms'de bir; bit = buton BASILI */
uint8_t IoPanel_TakeEvents(void);              /* yeni basis bitleri, okununca silinir */
uint8_t IoPanel_IsPressed(IopButton_t b);      /* debounce'lu kararli durum */

#endif
