#ifndef IO_PANEL_HW_H
#define IO_PANEL_HW_H

#include <stdint.h>

void    IoPanel_HwInit(void);                 /* USER CODE 2'de cagir */
void    IoPanel_HwShowFloor(uint8_t floor);   /* main / FSM baglami (ISR degil) */
void    IoPanel_HwSetLeds(uint8_t led_mask);  /* IOP_LED_* maskesi */
void    IoPanel_HwSample(void);               /* TIM3 10 ms callback'inden cagir */
uint8_t IoPanel_HwTakeEvents(void);           /* main'den guvenli olay okuma */

#endif
