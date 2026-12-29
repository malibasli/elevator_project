#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stdint.h>

#define PROTO_LINE_MAX   32u     /* en uzun komut satiri (NUL haric 31) */
#define PROTO_RESP_MAX   64u     /* en uzun yanit icin yeterli tampon */

/* ---- 1) Bayt akisindan satir toplama ---- */
typedef struct {
    char    line[PROTO_LINE_MAX];
    uint8_t len;
    uint8_t overflow;            /* satir cok uzadi: sonuna kadar yoksay */
} ProtoLine_t;

typedef enum {
    PROTO_LINE_NONE = 0,         /* satir henuz bitmedi (veya bos satir) */
    PROTO_LINE_READY,            /* line[] hazir, NUL ile bitmis */
    PROTO_LINE_TOO_LONG          /* satir bitti ama tasmisti -> ERR */
} ProtoLineResult_t;

void              Proto_LineInit(ProtoLine_t *p);
/* READY donerse line[] islendikten sonra cagiran Proto_LineInit() cagirmalidir */
ProtoLineResult_t Proto_LineFeed(ProtoLine_t *p, uint8_t c);

/* ---- 2) Komut ayristirma ---- */
typedef enum {
    CMD_INVALID = 0, CMD_GET_STATUS, CMD_GET_LOG, CMD_CALL, CMD_STOP, CMD_CLR, CMD_GET_EVT
} ProtoCmdId_t;

typedef struct { ProtoCmdId_t id; uint8_t arg; } ProtoCmd_t;

ProtoCmd_t Proto_Parse(const char *line);

/* ---- 3) Yanit verileri ve FSM'in saglayacagi islemler ---- */
typedef enum {
    PSTATE_IDLE = 0, PSTATE_MOVING, PSTATE_DOOR, PSTATE_OVERLOAD, PSTATE_LOCKED,
    PSTATE_FAULT_OPEN, PSTATE_FAULT_SHORT     /* sadece STATUS yaniti icin */
} ProtoState_t;

typedef struct {
    uint8_t      floor;          /* 0-3 */
    uint16_t     load_kg;
    uint16_t     vref_mv;        /* 0-3300 */
    ProtoState_t state;
} ProtoStatus_t;

typedef struct {
    uint8_t  last_floor;
    uint16_t trips;
    uint16_t alarms;
} ProtoLog_t;

typedef enum { PROTO_CALL_OK = 0, PROTO_CALL_OVERLOAD, PROTO_CALL_LOCKED } ProtoCallResult_t;

typedef struct {
    void              (*get_status)(ProtoStatus_t *s);
    ProtoCallResult_t (*call)(uint8_t floor);
    void              (*stop)(void);
    uint8_t           (*clr)(void);          /* 1 = basarili, 0 = reddedildi */
    void              (*get_log)(ProtoLog_t *l);
    uint8_t           (*get_evt)(void);      /* donanim buton bildirimi (okununca silinir) */
} ProtoHandlers_t;

/* ---- 4) Tek cagrida: satir -> islem -> yanit metni ----
 * Donus: out[]'a yazilan bayt sayisi (CRLF dahil). */
uint16_t Proto_Handle(const char *line, const ProtoHandlers_t *h,
                      char *out, uint16_t out_size);
uint16_t Proto_ErrInvalid(char *out, uint16_t out_size);   /* ERR,INVALID_CMD */

const char *Proto_StateName(ProtoState_t s);

#endif
