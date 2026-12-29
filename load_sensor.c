#include "load_sensor.h"

static uint16_t win[LS_WINDOW];          /* son 16 ornek */
static uint8_t  idx;                     /* siradaki yazma yeri */
static uint8_t  count;                   /* kac ornek geldi (en fazla 16) */
static uint32_t sum;                     /* penceredeki toplam */
static volatile uint16_t last_raw;       /* son ham ornek */
static volatile uint16_t avg_raw;        /* filtrelenmis deger */
static LoadClass_t cur_cls;
static volatile LoadFault_t fault;       /* aktif ariza */
static uint8_t  low_cnt, high_cnt, ok_cnt;

/* filtre penceresini bosalt: ariza oncesi veriler kullanilmasin */
static void filter_reset(void)
{
    idx = 0; count = 0; sum = 0; avg_raw = 0;
}
// değişekn volatile ise bu güncel okuma zorunluluğundandır.
//derleyici değeri CPU reg den önbelleğe alıp sabit sanmasını önler.

// burada başlangıç okuması için
// initialize ediliyor değişkenler
void LoadSensor_Init(void)
{
    for (uint8_t i = 0; i < LS_WINDOW; i++) win[i] = 0;
    idx = 0; count = 0; sum = 0;
    last_raw = 0; avg_raw = 0;
    cur_cls = LOAD_LIGHT;
    fault = LS_FAULT_NONE;
    low_cnt = 0; high_cnt = 0; ok_cnt = 0;
}

/* ADC kesmesinden cagrilir: kisa ve hizli olmali */
//Bu fonksiyon her 10 ms'de bir ADC ölçümü bittiğinde
//kesme (interrupt) içinden çağrılır ve raw parametresiyle
//yeni ADC sayısını alır
void LoadSensor_PushSample(uint16_t raw)
{
    if (raw > LS_ADC_MAX) raw = LS_ADC_MAX;
    last_raw = raw;

    /* ---- aralik kontrolu: HAM ornek uzerinde, filtreden ONCE ---- */
    if (raw < LS_FAULT_LOW_RAW) {
        high_cnt = 0; ok_cnt = 0;
        if (low_cnt < LS_FAULT_SAMPLES) low_cnt++;
        if (low_cnt >= LS_FAULT_SAMPLES) { fault = LS_FAULT_OPEN; filter_reset(); }
        return;                              /* hatali ornek filtreye girmez */
    }
    if (raw > LS_FAULT_HIGH_RAW) {
        low_cnt = 0; ok_cnt = 0;
        if (high_cnt < LS_FAULT_SAMPLES) high_cnt++;
        if (high_cnt >= LS_FAULT_SAMPLES) { fault = LS_FAULT_SHORT; filter_reset(); }
        return;
    }
    low_cnt = 0; high_cnt = 0;
    if (fault != LS_FAULT_NONE) {
        if (++ok_cnt >= LS_OK_SAMPLES) { fault = LS_FAULT_NONE; ok_cnt = 0; }
    }

    if (count < LS_WINDOW) count++;
    else                   sum -= win[idx];     /* en eski ornegi at */

    win[idx] = raw;
    sum += raw;
    idx = (uint8_t)((idx + 1u) % LS_WINDOW);

    avg_raw = (uint16_t)(sum / count);
    // 16 ölçümün ortalamsı bulunur
}

// main.c de last ve avg değerlerine ulaşmak için koyulmuşutr.
uint16_t LoadSensor_GetRaw(void)    { return last_raw; }
uint16_t LoadSensor_GetRawAvg(void) { return avg_raw; }

LoadFault_t LoadSensor_GetFault(void) { return fault; }

//Oran-orantı: LS_ADC_ZERO = 0 kg, LS_ADC_FULL = 600 kg (yuvarlamalı)
static uint16_t raw_to_kg(uint16_t raw)
{
    const uint32_t span = LS_ADC_FULL - LS_ADC_ZERO;
    if (raw <= LS_ADC_ZERO) return 0u;
    if (raw >= LS_ADC_FULL) return LS_KG_MAX;
    return (uint16_t)(((uint32_t)(raw - LS_ADC_ZERO) * LS_KG_MAX + span / 2u) / span);
}

/* main'den cagrilir. Sinifta histerezis var: sinirda gidip gelmez */
//main.c içindeki while(1) döngüsünde sürekli çağrılır.
//Ortalaması alınmış avg_raw değerini kilograma çevirir (kg)
//ve cur_cls değişkeninin o anki durumuna bakarak sınıf
//değiştirip değiştirmeyeceğine karar verir:
void LoadSensor_GetInfo(LoadInfo_t *info)
{
    uint16_t kg = raw_to_kg(avg_raw);

    switch (cur_cls) {
    case LOAD_LIGHT:
        if      (kg > LS_OVER_KG)   cur_cls = LOAD_OVER;
        else if (kg >= LS_HEAVY_KG) cur_cls = LOAD_HEAVY;
        break;
    case LOAD_HEAVY:
        if      (kg > LS_OVER_KG)               cur_cls = LOAD_OVER;
        else if (kg + LS_HYST_KG < LS_HEAVY_KG) cur_cls = LOAD_LIGHT;
        break;
    case LOAD_OVER:
        if (kg + LS_HYST_KG <= LS_OVER_KG)
            cur_cls = (kg >= LS_HEAVY_KG) ? LOAD_HEAVY : LOAD_LIGHT;
        break;
    }
    info->load_kg = kg;
    info->cls     = cur_cls;
}
