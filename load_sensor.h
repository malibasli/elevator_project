#ifndef LOAD_SENSOR_H
#define LOAD_SENSOR_H

#include <stdint.h>
//sabit bit genişliğindeki uint_8, uint_16 gibi veri tipleri için

#define LS_WINDOW    16u     /* filtre pencere boyutu */
#define LS_ADC_MAX   4095u   /* 12-bit ADC tavan degeri */
#define LS_KG_MAX    600u    /* potansiyometre sonu = 600 kg */
#define LS_HEAVY_KG  200u    /* bu degerden itibaren AGIR */
#define LS_OVER_KG   450u    /* bunun ustu ASIRI YUK */
#define LS_HYST_KG   5u     /* sinirda titremeyi onleyen pay */

/* ---- Sensor ariza tespiti (BIT) ---- */
#define LS_FAULT_LOW_RAW    248u   /* 0.20 V alti: kopuk / GND'ye kisa devre */
#define LS_FAULT_HIGH_RAW   3723u  /* 3.00 V ustu: beslemeye kisa devre */
/* Pot uclari (1k alt + 1.8k ust + 400k pull-down). OLCUP GUNCELLE: g_avg */
#define LS_ADC_ZERO         310u   /* pot en dusuk = 0 kg */
#define LS_ADC_FULL         3428u  /* pot en yuksek = 600 kg */
#define LS_FAULT_SAMPLES    5u     /* 5 x 10 ms ardisik hatali -> ariza */
#define LS_OK_SAMPLES       20u    /* 200 ms ardisik saglam -> ariza gecti (>= LS_WINDOW) */

typedef enum { LS_FAULT_NONE = 0, LS_FAULT_OPEN, LS_FAULT_SHORT } LoadFault_t;

typedef enum { LOAD_LIGHT = 0, LOAD_HEAVY, LOAD_OVER } LoadClass_t;

typedef struct {
    uint16_t    load_kg;     /* filtrelenmis agirlik (kg) */
    LoadClass_t cls;         /* yuk sinifi */
} LoadInfo_t;

void     LoadSensor_Init(void);
void     LoadSensor_PushSample(uint16_t raw);   /* SADECE ADC kesmesinden cagrilir */
uint16_t LoadSensor_GetRaw(void);               /* son ham ornek (0-4095) */
uint16_t LoadSensor_GetRawAvg(void);            /* filtrelenmis ham deger */
void     LoadSensor_GetInfo(LoadInfo_t *info);  /* SADECE main'den cagrilir */
LoadFault_t LoadSensor_GetFault(void);          /* su an aktif ariza */

#endif
