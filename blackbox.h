#ifndef BLACKBOX_H
#define BLACKBOX_H

#include <stdint.h>

#define BB_MAGIC     0xA5u
#define BB_VERSION   0x01u
#define BB_REC_SIZE  8u      /* 24C02 sayfa boyu = 8 bayt: tek sayfa yazimi atomik */

typedef struct {
    uint8_t  last_floor;     /* 0-3 */
    uint16_t trips;          /* toplam sefer */
    uint16_t alarms;         /* toplam alarm */
} BbData_t;

/* Kayit duzeni (8 bayt):
 * [0]=MAGIC [1]=kat [2..3]=sefer(LE) [4..5]=alarm(LE) [6]=VERSION [7]=CRC8([0..6]) */

void     Bb_Init(void);
void     Bb_Encode(const BbData_t *d, uint8_t *buf);
uint8_t  Bb_Decode(const uint8_t *buf, BbData_t *d); /* 1 = gecerli */
uint8_t  Bb_Load(const uint8_t *buf);                /* 1 = gecerliydi; 0 = varsayilana donuldu (+yazilacak) */

/* SADECE main baglamindan cagrilir (ISR'den degil) */
void     Bb_NoteFloor(uint8_t floor);
void     Bb_NoteTrip(void);
void     Bb_NoteAlarm(void);

const BbData_t *Bb_Get(void);
uint8_t  Bb_TakeDirty(uint8_t *buf);                 /* 1 ise buf'a yazilacak kayit konuldu */
void     Bb_MarkDirty(void);

#endif
