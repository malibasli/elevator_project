#include "speed_ref_hw.h"
#include "speed_ref.h"
#include "main.h"

extern TIM_HandleTypeDef htim2;   /* main.c'de tanimli */
//Yeni bir zamanlayıcı nesnesi yaratmak yerine main.c içinde
//CubeMX tarafından yapılandırılmış (PA1, 20 kHz, ARR = 4799) htim2 örneğine bağlanır.

static volatile uint16_t cur_mv;

void SpeedRef_HwInit(void)
{
    cur_mv = 0;
    __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_2, 0); // PWM çıkışı fiziksel pine verilir.
    HAL_TIM_PWM_Start(&htim2, TIM_CHANNEL_2);
}

void SpeedRef_HwSetMv(uint16_t mv)
{
    uint32_t arr = __HAL_TIM_GET_AUTORELOAD(&htim2); // TIM2->ARR (4799) değerini doğrudan donanımdan okur;
    cur_mv = mv;
    __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_2, SpeedRef_MvToCcr(mv, arr)); // TIM2->CCR2 yazmacına aktarılır.
}

/* Tek yazmac yazimi: EXTI ISR icinde guvenle kullanilir */
void SpeedRef_HwKill(void)
{
    cur_mv = 0;
    __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_2, 0);
}

uint16_t SpeedRef_HwGetMv(void) { return cur_mv; }
