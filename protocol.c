#include "protocol.h"
#include <string.h>

/* ---------- satir toplama ---------- */
void Proto_LineInit(ProtoLine_t *p)
{
    p->len = 0; p->overflow = 0; p->line[0] = '\0';
}

ProtoLineResult_t Proto_LineFeed(ProtoLine_t *p, uint8_t c)
{
    if (c == '\r' || c == '\n') {                  /* satir sonu: CR, LF veya CRLF */
        ProtoLineResult_t r = PROTO_LINE_NONE;
        if (p->overflow)        r = PROTO_LINE_TOO_LONG;
        else if (p->len > 0u) { p->line[p->len] = '\0'; r = PROTO_LINE_READY; }
        if (r != PROTO_LINE_READY) { p->len = 0; p->overflow = 0; }
        return r;
    }
    if (p->overflow) return PROTO_LINE_NONE;
    if (p->len >= PROTO_LINE_MAX - 1u) { p->overflow = 1; return PROTO_LINE_NONE; }
    p->line[p->len++] = (char)c;
    return PROTO_LINE_NONE;
}

/* ---------- ayristirma ---------- */
ProtoCmd_t Proto_Parse(const char *line)
{
    ProtoCmd_t c = { CMD_INVALID, 0 };

    if      (strcmp(line, "GET,STATUS") == 0) c.id = CMD_GET_STATUS;
    else if (strcmp(line, "GET,LOG")    == 0) c.id = CMD_GET_LOG;
    else if (strcmp(line, "GET,EVT")    == 0) c.id = CMD_GET_EVT;
    else if (strcmp(line, "STOP")       == 0) c.id = CMD_STOP;
    else if (strcmp(line, "CLR")        == 0) c.id = CMD_CLR;
    else if (strncmp(line, "CALL,", 5)  == 0 &&
             line[5] >= '0' && line[5] <= '3' && line[6] == '\0') {
        c.id = CMD_CALL;
        c.arg = (uint8_t)(line[5] - '0');
    }
    return c;
}

const char *Proto_StateName(ProtoState_t s)
{
    switch (s) {
    case PSTATE_IDLE:     return "IDLE";
    case PSTATE_MOVING:   return "MOVING";
    case PSTATE_DOOR:     return "DOOR";
    case PSTATE_OVERLOAD: return "OVERLOAD";
    case PSTATE_LOCKED:   return "LOCKED";
    case PSTATE_FAULT_OPEN:  return "FAULT_OPEN";
    case PSTATE_FAULT_SHORT: return "FAULT_SHORT";
    default:              return "IDLE";
    }
}

/* ---------- yanit olusturma (snprintf YOK: stack/heap'e dokunmaz) ---------- */
typedef struct { char *p; uint16_t n; uint16_t cap; uint8_t err; } Wr_t;

static void w_ch(Wr_t *w, char c)
{
    if (w->n + 1u < w->cap) { w->p[w->n++] = c; w->p[w->n] = '\0'; }
    else w->err = 1;
}
static void w_str(Wr_t *w, const char *s) { while (*s) w_ch(w, *s++); }
static void w_u(Wr_t *w, uint32_t v)
{
    char t[10]; uint8_t i = 0;
    do { t[i++] = (char)('0' + (v % 10u)); v /= 10u; } while (v && i < 10u);
    while (i) w_ch(w, t[--i]);
}
static void w_volt(Wr_t *w, uint16_t mv)           /* 1850 -> "1.85" */
{
    w_u(w, mv / 1000u);
    w_ch(w, '.');
    uint16_t f = (uint16_t)((mv % 1000u) / 10u);
    w_ch(w, (char)('0' + f / 10u));
    w_ch(w, (char)('0' + f % 10u));
}
static uint16_t w_end(Wr_t *w) { w_str(w, "\r\n"); return w->n; }
static void w_init(Wr_t *w, char *out, uint16_t size)
{
    w->p = out; w->n = 0; w->cap = size; w->err = 0;
    if (size) out[0] = '\0';
}

uint16_t Proto_ErrInvalid(char *out, uint16_t out_size)
{
    Wr_t w; w_init(&w, out, out_size);
    w_str(&w, "ERR,INVALID_CMD");
    return w_end(&w);
}

uint16_t Proto_Handle(const char *line, const ProtoHandlers_t *h,
                      char *out, uint16_t out_size)
{
    Wr_t w; w_init(&w, out, out_size);
    ProtoCmd_t c = Proto_Parse(line);

    if (h == 0) return Proto_ErrInvalid(out, out_size);

    switch (c.id) {
    case CMD_GET_STATUS:
        if (!h->get_status) break;
        {
            ProtoStatus_t s;
            h->get_status(&s);
            w_str(&w, "STATUS,");
            w_u(&w, s.floor);   w_ch(&w, ',');
            w_u(&w, s.load_kg); w_ch(&w, ',');
            w_volt(&w, s.vref_mv); w_ch(&w, ',');
            w_str(&w, Proto_StateName(s.state));
            return w_end(&w);
        }
    case CMD_GET_LOG:
        if (!h->get_log) break;
        {
            ProtoLog_t l;
            h->get_log(&l);
            w_str(&w, "LOG,");
            w_u(&w, l.last_floor); w_ch(&w, ',');
            w_u(&w, l.trips);      w_ch(&w, ',');
            w_u(&w, l.alarms);
            return w_end(&w);
        }
    case CMD_GET_EVT:
        if (!h->get_evt) break;
        w_str(&w, "EVT,");
        w_u(&w, h->get_evt());
        return w_end(&w);
    case CMD_CALL:
        if (!h->call) break;
        switch (h->call(c.arg)) {
        case PROTO_CALL_OK:       w_str(&w, "OK");           break;
        case PROTO_CALL_OVERLOAD: w_str(&w, "ERR,OVERLOAD"); break;
        default:                  w_str(&w, "ERR,LOCKED");   break;
        }
        return w_end(&w);
    case CMD_STOP:
        if (!h->stop) break;
        h->stop();
        w_str(&w, "OK");
        return w_end(&w);
    case CMD_CLR:
        if (!h->clr) break;
        w_str(&w, h->clr() ? "OK" : "ERR,LOCKED");
        return w_end(&w);
    default:
        break;
    }
    return Proto_ErrInvalid(out, out_size);
}
