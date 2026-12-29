#ifndef RING_BUFFER_H
#define RING_BUFFER_H

#include <stdint.h>

#define RB_SIZE   256u               /* 2'nin kuvveti olmak ZORUNDA */
#define RB_MASK   (RB_SIZE - 1u)

/* Tek uretici (USB ISR) + tek tuketici (main) icin kilitsiz tampon.
 * head'i sadece uretici, tail'i sadece tuketici yazar. */
typedef struct {
    volatile uint8_t  buf[RB_SIZE];
    volatile uint16_t head;          /* siradaki yazma yeri */
    volatile uint16_t tail;          /* siradaki okuma yeri */
    volatile uint16_t dropped;       /* tampon doluyken atilan bayt sayisi */
} RingBuf_t;

void     Rb_Init(RingBuf_t *rb);
uint8_t  Rb_Put(RingBuf_t *rb, uint8_t b);     /* SADECE ISR: 1 = yazildi, 0 = dolu */
uint8_t  Rb_Get(RingBuf_t *rb, uint8_t *b);    /* SADECE main: 1 = okundu, 0 = bos */
uint16_t Rb_Count(const RingBuf_t *rb);
uint16_t Rb_Dropped(const RingBuf_t *rb);

#endif
