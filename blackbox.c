#include "blackbox.h"

static BbData_t data;
static uint8_t  dirty;

static uint8_t crc8(const uint8_t *p, uint8_t n)      /* poli 0x07 */
{
    uint8_t c = 0;
    while (n--) {
        c ^= *p++;
        for (uint8_t i = 0; i < 8; i++)
            c = (c & 0x80u) ? (uint8_t)((c << 1) ^ 0x07u) : (uint8_t)(c << 1);
    }
    return c;
}

static void set_defaults(void)
{
    data.last_floor = 0; data.trips = 0; data.alarms = 0;
}

void Bb_Init(void) { set_defaults(); dirty = 0; }

void Bb_Encode(const BbData_t *d, uint8_t *buf)
{
    buf[0] = BB_MAGIC;
    buf[1] = d->last_floor;
    buf[2] = (uint8_t)(d->trips & 0xFFu);
    buf[3] = (uint8_t)(d->trips >> 8);
    buf[4] = (uint8_t)(d->alarms & 0xFFu);
    buf[5] = (uint8_t)(d->alarms >> 8);
    buf[6] = BB_VERSION;
    buf[7] = crc8(buf, 7);
}

uint8_t Bb_Decode(const uint8_t *buf, BbData_t *d)
{
    if (buf[0] != BB_MAGIC)        return 0;
    if (buf[6] != BB_VERSION)      return 0;
    if (buf[7] != crc8(buf, 7))    return 0;
    if (buf[1] > 3u)               return 0;
    d->last_floor = buf[1];
    d->trips  = (uint16_t)(buf[2] | ((uint16_t)buf[3] << 8));
    d->alarms = (uint16_t)(buf[4] | ((uint16_t)buf[5] << 8));
    return 1;
}

uint8_t Bb_Load(const uint8_t *buf)
{
    BbData_t tmp;
    if (Bb_Decode(buf, &tmp)) { data = tmp; dirty = 0; return 1; }
    set_defaults();
    dirty = 1;                      /* bos/bozuk EEPROM: temiz kayit yaz */
    return 0;
}

void Bb_NoteFloor(uint8_t floor)
{
    if (floor > 3u || floor == data.last_floor) return;
    data.last_floor = floor;
    dirty = 1;
}

void Bb_NoteTrip(void)
{
    if (data.trips < 0xFFFFu) data.trips++;
    dirty = 1;
}

void Bb_NoteAlarm(void)
{
    if (data.alarms < 0xFFFFu) data.alarms++;
    dirty = 1;
}

const BbData_t *Bb_Get(void) { return &data; }

uint8_t Bb_TakeDirty(uint8_t *buf)
{
    if (!dirty) return 0;
    Bb_Encode(&data, buf);
    dirty = 0;
    return 1;
}

void Bb_MarkDirty(void) { dirty = 1; }
