#ifndef ELEVATOR_H
#define ELEVATOR_H

#include <stdint.h>
#include "load_sensor.h"
#include "protocol.h"          /* ProtoState_t */

#define EL_TOP_FLOOR         3u
#define EL_FLOOR_WORK        600u   /* bir kat = 200 birim is */
#define EL_STEP_LIGHT        2u     /* tick basina: 100 tick = 1.0 s / kat */
#define EL_STEP_HEAVY        1u     /* 200 tick = 2.0 s / kat */
#define EL_DOOR_TICKS        300u   /* 3 s */
#define EL_PC_TIMEOUT_TICKS  300u   /* 3 s PC sessizligi */

#define EL_EV_TRIP   0x01u          /* yeni sefer basladi */
#define EL_EV_ALARM  0x02u          /* acil stop / asiri yuk girisi */

/* Donanim buton bildirimi (GET,EVT ile PC'ye gider, okununca silinir) */
#define EL_NT_UP        0x01u       /* UP butonuna basildi */
#define EL_NT_DOWN      0x02u       /* DOWN butonuna basildi */
#define EL_NT_REJ_LOCK  0x04u       /* kilitli oldugu icin yok sayildi */
#define EL_NT_REJ_OVER  0x08u       /* asiri yuk oldugu icin yok sayildi */
#define EL_NT_EDGE      0x10u       /* en ust/alt katta, gidilecek kat yok */

typedef enum { EL_CALL_OK = 0, EL_CALL_OVERLOAD, EL_CALL_LOCKED } ElCallResult_t;

typedef struct {
    LoadClass_t load_cls;
    uint8_t     up_ev;              /* 1 = UP butonuna yeni basildi */
    uint8_t     down_ev;
} ElIn_t;

void           El_Init(uint8_t start_floor);
void           El_Tick(const ElIn_t *in);       /* 10 ms'de bir, SADECE main */

void           El_EstopIsr(void);               /* ISR'den cagrilabilir */
uint8_t        El_EstopLatched(void);

/* Asagidakiler SADECE main baglamindan */
ElCallResult_t El_Call(uint8_t floor);
void           El_Stop(void);                   /* uzaktan acil stop */
uint8_t        El_Clr(uint8_t estop_btn_pressed);   /* 1 = kilit kalkti, 0 = buton hala basili */
void           El_PcSeen(void);                 /* PC'den satir geldi */

uint8_t        El_Floor(void);
int8_t         El_Dir(void);
ProtoState_t   El_State(void);
uint16_t       El_SpeedMv(LoadClass_t cls);     /* PWM hedefi (mV) */
uint8_t        El_TakeEvents(void);             /* EL_EV_* bitleri, okununca silinir */
uint8_t        El_TakeNotice(void);             /* EL_NT_* bitleri, okununca silinir */

#endif
