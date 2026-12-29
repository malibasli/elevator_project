#ifndef SPEED_REF_HW_H
#define SPEED_REF_HW_H

#include <stdint.h>

void     SpeedRef_HwInit(void);			// açılışta pwm = darbe gebişliğinde başlar
void     SpeedRef_HwSetMv(uint16_t mv);   /* main / FSM baglamindan */
void     SpeedRef_HwKill(void);           /* ISR'den cagrilabilir: CCR = 0 */
uint16_t SpeedRef_HwGetMv(void);          /* STATUS paketindeki V_REF icin */

#endif
