#ifndef BLACKBOX_HW_H
#define BLACKBOX_HW_H

#include <stdint.h>

uint8_t BlackBox_HwInit(void);   /* USER CODE 2: EEPROM'u oku. 1 = gecerli kayit bulundu */
void    BlackBox_HwTask(void);   /* while(1) icinden: bekleyen kaydi yazar, bloklamaz */
uint8_t BlackBox_HwBusy(void);   /* 1 = yazma bekliyor / EEPROM mesgul */

#endif
