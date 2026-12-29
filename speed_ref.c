#include "speed_ref.h"

uint16_t SpeedRef_TargetMv(LoadClass_t cls)
{
    switch (cls) {
    case LOAD_LIGHT: return SR_LIGHT_MV;
    case LOAD_HEAVY: return SR_HEAVY_MV;
    case LOAD_OVER:
    default:         return SR_OVER_MV;   /* bilinmeyen durumda guvenli taraf: 0 V */
    }
}

/* duty = mv / 3300; CCR = duty * (ARR+1), yuvarlamali */
uint32_t SpeedRef_MvToCcr(uint16_t mv, uint32_t arr)
{
    if (mv > SR_VMAX_MV) mv = SR_VMAX_MV; //hatalı yüksek bir milivolt değeri gelirse PWM doluluk oranının %100'ü aşmasını engeller.
    uint32_t period = arr + 1u;
    return ((uint32_t)mv * period + SR_VMAX_MV / 2u) / SR_VMAX_MV;
}
