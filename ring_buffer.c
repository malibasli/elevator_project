#include "ring_buffer.h"

void Rb_Init(RingBuf_t *rb)
{
    rb->head = 0; rb->tail = 0; rb->dropped = 0;
}

uint8_t Rb_Put(RingBuf_t *rb, uint8_t b)
{
    uint16_t next = (uint16_t)((rb->head + 1u) & RB_MASK);
    if (next == rb->tail) {                    /* dolu: bir yer bos birakilir */
        if (rb->dropped < 0xFFFFu) rb->dropped++;
        return 0;
    }
    rb->buf[rb->head] = b;                     /* once veri, sonra head */
    rb->head = next;
    return 1;
}

uint8_t Rb_Get(RingBuf_t *rb, uint8_t *b)
{
    if (rb->tail == rb->head) return 0;
    *b = rb->buf[rb->tail];
    rb->tail = (uint16_t)((rb->tail + 1u) & RB_MASK);
    return 1;
}

uint16_t Rb_Count(const RingBuf_t *rb)
{
    return (uint16_t)((rb->head - rb->tail) & RB_MASK);
}

uint16_t Rb_Dropped(const RingBuf_t *rb) { return rb->dropped; }
