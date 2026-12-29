#ifndef SPEED_REF_H
#define SPEED_REF_H

#include <stdint.h>
#include "load_sensor.h"
// yük sınıflarını (LOAD_LIGHT, LOAD_HEAVY, LOAD_OVER) taşıyan LoadClass_t yapısını içeri aktarır.

#define SR_VMAX_MV    3300u   /* PWM tam duty = 3.3 V */
#define SR_LIGHT_MV   3000u   /* LIGHT: tam hiz referansi */
#define SR_HEAVY_MV   1500u   /* HEAVY: dusuk hiz referansi */
#define SR_OVER_MV    0u      /* OVER: hareket kilidi */
// Sayıların sonundaki u (unsigned) eki, işaretli–işaretsiz tip uyuşmazlıklarını engeller.

uint16_t SpeedRef_TargetMv(LoadClass_t cls);
uint32_t SpeedRef_MvToCcr(uint16_t mv, uint32_t arr);

#endif
