#include "elevator.h"
#include "speed_ref.h"

#define BIT(f)  ((uint8_t)(1u << (f)))

static ProtoState_t state    = PSTATE_IDLE;
static ProtoState_t resume   = PSTATE_IDLE;     /* OVERLOAD'dan donulecek durum */
static uint8_t      cur_floor;
static int8_t       dir;
static uint8_t      pending;                    /* bekleyen kat cagrilari */
static uint16_t     progress;
static uint16_t     door_ticks;
static uint16_t     pc_idle;
static uint8_t      pc_armed, pc_lost;
static uint8_t      estop_prev, ev_flags;
static volatile uint8_t estop_latch;
static uint8_t      notice;                     /* donanim buton bildirimleri */

void El_Init(uint8_t start_floor)
{
    cur_floor = (start_floor <= EL_TOP_FLOOR) ? start_floor : 0u;
    state = PSTATE_IDLE; resume = PSTATE_IDLE;
    dir = 0; pending = 0; progress = 0; door_ticks = 0;
    pc_idle = 0; pc_armed = 0; pc_lost = 0;
    estop_prev = 0; ev_flags = 0; estop_latch = 0; notice = 0;
}

static void add_call(uint8_t f)
{
    if (f > EL_TOP_FLOOR) return;
    if (state == PSTATE_DOOR && f == cur_floor) { door_ticks = EL_DOOR_TICKS; return; }
    pending |= BIT(f);
}

/* Yon tercihi: mevcut yonde devam, yoksa tersi */
static int8_t pick_dir(void)
{
    uint8_t above = (uint8_t)(pending & ((0x0Fu << (cur_floor + 1u)) & 0x0Fu));
    uint8_t below = (uint8_t)(pending & ((1u << cur_floor) - 1u));

    if (dir >= 0) { if (above) return 1;  if (below) return -1; }
    else          { if (below) return -1; if (above) return 1;  }
    return 0;
}

void El_Tick(const ElIn_t *in)
{
    uint8_t latch = estop_latch;
    uint8_t btn = (uint8_t)((in->up_ev ? EL_NT_UP : 0u) | (in->down_ev ? EL_NT_DOWN : 0u));

    /* 1) acil stop kenari -> alarm olayi (tek sefer) */
    if (latch && !estop_prev) ev_flags |= EL_EV_ALARM;
    estop_prev = latch;

    /* 2) PC timeout */
    if (pc_armed && !pc_lost && ++pc_idle >= EL_PC_TIMEOUT_TICKS) pc_lost = 1;

    /* 3) kilit: kabin olduğu yerde donar */
    if (latch || pc_lost) {
        if (btn) notice |= (uint8_t)(btn | EL_NT_REJ_LOCK);
        if (state != PSTATE_LOCKED) {
            state = PSTATE_LOCKED; pending = 0; progress = 0; dir = 0;
        }
        return;
    }
    if (state == PSTATE_LOCKED) state = PSTATE_IDLE;

    /* 4) asiri yuk */
    if (in->load_cls == LOAD_OVER) {
        if (btn) notice |= (uint8_t)(btn | EL_NT_REJ_OVER);
        if (state != PSTATE_OVERLOAD) {
            resume = state; state = PSTATE_OVERLOAD; ev_flags |= EL_EV_ALARM;
        }
        return;
    }
    if (state == PSTATE_OVERLOAD) {
        state = resume;
        if (state == PSTATE_DOOR) door_ticks = EL_DOOR_TICKS;
    }

    /* 5) kat butonlari: kabinin bulundugu kata gore bir ust / bir alt */
    if (in->up_ev) {
        notice |= EL_NT_UP;
        if (cur_floor < EL_TOP_FLOOR) add_call((uint8_t)(cur_floor + 1u));
        else                          notice |= EL_NT_EDGE;
    }
    if (in->down_ev) {
        notice |= EL_NT_DOWN;
        if (cur_floor > 0u) add_call((uint8_t)(cur_floor - 1u));
        else                notice |= EL_NT_EDGE;
    }

    /* 6) durum makinesi */
    switch (state) {
    case PSTATE_IDLE:
        if (pending & BIT(cur_floor)) {
            pending &= (uint8_t)~BIT(cur_floor);
            state = PSTATE_DOOR; door_ticks = EL_DOOR_TICKS;
        } else {
            int8_t d = pick_dir();
            if (d) { dir = d; state = PSTATE_MOVING; progress = 0; ev_flags |= EL_EV_TRIP; }
            else   { dir = 0; }
        }
        break;

    case PSTATE_MOVING:
        progress += (in->load_cls == LOAD_HEAVY) ? EL_STEP_HEAVY : EL_STEP_LIGHT;
        if (progress >= EL_FLOOR_WORK) {
            progress = 0;
            cur_floor = (uint8_t)(cur_floor + dir);
            if (pending & BIT(cur_floor)) {
                pending &= (uint8_t)~BIT(cur_floor);
                state = PSTATE_DOOR; door_ticks = EL_DOOR_TICKS;
            } else if (pick_dir() != dir) {
                state = PSTATE_IDLE;
            }
        }
        break;

    case PSTATE_DOOR:
        if (door_ticks) door_ticks--;
        else            state = PSTATE_IDLE;
        break;

    default:
        state = PSTATE_IDLE;
        break;
    }
}

void    El_EstopIsr(void)       { estop_latch = 1; }
uint8_t El_EstopLatched(void)   { return estop_latch; }

ElCallResult_t El_Call(uint8_t f)
{
    if (estop_latch || pc_lost)     return EL_CALL_LOCKED;
    if (state == PSTATE_OVERLOAD)   return EL_CALL_OVERLOAD;
    add_call(f);
    return EL_CALL_OK;
}

void El_Stop(void) { estop_latch = 1; }
uint8_t El_Clr(uint8_t estop_btn_pressed)
{
    if (estop_btn_pressed) return 0u;       /* buton hala basili: kilit kalkmaz */
    estop_latch = 0;
    return 1u;
}
void El_PcSeen(void) { pc_armed = 1; pc_idle = 0; pc_lost = 0; }

uint8_t      El_Floor(void) { return cur_floor; }
int8_t       El_Dir(void)   { return dir; }
ProtoState_t El_State(void) { return state; }

uint16_t El_SpeedMv(LoadClass_t cls)
{
    return (state == PSTATE_MOVING && !estop_latch) ? SpeedRef_TargetMv(cls) : 0u;
}

uint8_t El_TakeEvents(void) { uint8_t e = ev_flags; ev_flags = 0; return e; }
uint8_t El_TakeNotice(void) { uint8_t n = notice; notice = 0; return n; }
