#include "io_panel_hw.h"
#include "io_panel.h"
#include "main.h"

typedef struct { GPIO_TypeDef *port; uint16_t pin; } IopPin_t;

/* a, b, c, d, e, f, g  (bit0..bit6) */
static const IopPin_t seg_pins[7] = {
    { GPIOA, GPIO_PIN_2 }, { GPIOA, GPIO_PIN_3 }, { GPIOA, GPIO_PIN_4 },
    { GPIOA, GPIO_PIN_5 }, { GPIOA, GPIO_PIN_6 }, { GPIOA, GPIO_PIN_7 },
    { GPIOB, GPIO_PIN_10 }
};

/* yon yukari, yon asagi, kapi, alarm (bit0..bit3) */
static const IopPin_t led_pins[4] = {
    { GPIOB, GPIO_PIN_12 }, { GPIOB, GPIO_PIN_13 },
    { GPIOB, GPIO_PIN_14 }, { GPIOB, GPIO_PIN_15 }
};

/* IopButton_t sirasi: UP, DOWN, ESTOP. Hepsi pull-up, basili = LOW */
static const IopPin_t btn_pins[IOP_BTN_COUNT] = {
    { GPIOB, GPIO_PIN_1 }, { GPIOB, GPIO_PIN_5 }, { GPIOB, GPIO_PIN_0 }
};

/* mantiksal "yanik" -> MCU pin seviyesi (polarite tek yerde) */
static GPIO_PinState on_off(uint8_t on)
{
    return (((on != 0u) ? 1 : 0) == (IOP_ON_LEVEL_HIGH ? 1 : 0)) ? GPIO_PIN_SET : GPIO_PIN_RESET;
}

static void write_mask(const IopPin_t *p, uint8_t n, uint8_t mask)
{
    for (uint8_t i = 0; i < n; i++)
        HAL_GPIO_WritePin(p[i].port, p[i].pin, on_off((mask >> i) & 1u));
}

void IoPanel_HwInit(void)
{
    IoPanel_Init();
    write_mask(seg_pins, 7, 0);   /* hepsi sonuk */
    write_mask(led_pins, 4, 0);
}

void IoPanel_HwShowFloor(uint8_t floor)
{
    write_mask(seg_pins, 7, IoPanel_SegMask(floor));
}

void IoPanel_HwSetLeds(uint8_t led_mask)
{
    write_mask(led_pins, 4, led_mask);
}


void IoPanel_HwSample(void)
{
    uint8_t raw = 0;
    for (uint8_t b = 0; b < IOP_BTN_COUNT; b++)
        if (HAL_GPIO_ReadPin(btn_pins[b].port, btn_pins[b].pin) == GPIO_PIN_RESET)
            raw |= IOP_BTN_MASK(b);
    IoPanel_Tick(raw);
}

/* main'den: oku-ve-sil islemi ISR ile cakismasin diye kesme kisa sure kapatilir */
uint8_t IoPanel_HwTakeEvents(void)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    uint8_t e = IoPanel_TakeEvents();
    __set_PRIMASK(primask);
    return e;
}
