/***************************************************************************//**
  @file     trace.c
  @brief    Execution trace and CPU accounting (iteration 6)
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "trace.h"
#include "debug_tp.h"
#include "hardware.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define NEST_MAX            8U          /**< ISR nesting levels tracked */
#define EXC_PIT0            (16U + (uint32_t)PIT0_IRQn)

#if (OS_CFG_TASK_REG_TBL_SIZE < 1u)
#error "The trace stores the task id in RegTbl[0]: OS_CFG_TASK_REG_TBL_SIZE must be >= 1"
#endif
#if (OS_CFG_APP_HOOKS_EN == 0u)
#error "The trace needs the application hooks (OS_CFG_APP_HOOKS_EN = 1)"
#endif

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static void task_switch_hook(void);
static void tick_hook(void);
static void record(uint8_t type, uint8_t id, uint16_t arg, uint32_t now);
static uint8_t task_id(const OS_TCB *tcb);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 * Written only with interrupts disabled (hooks, ISR prologue/epilogue with
 * PRIMASK set) and read by the task-level functions in critical sections.
 ******************************************************************************/

/* Registered tasks */
static OS_TCB     *task_tcb[TRACE_MAX_TASKS];
static const char *task_label[TRACE_MAX_TASKS];
static uint8_t     task_count = 1U;             /* id 0 = unregistered */

/* Accounting */
static uint32_t sw_ts;                          /**< Time of the last context switch */
static uint64_t isr_at_sw;                      /**< isr_total at that switch */
static uint64_t time_base;                      /**< 64-bit time at the last switch */
static uint64_t isr_total;
static uint64_t sleep_total;
static uint64_t task_total[TRACE_MAX_TASKS];
static uint32_t switches;
static uint32_t wakeups;
static uint8_t  cur_id;                         /**< Task running (as seen by the hook) */
static bool     started;                        /**< The first switch has been seen */

/* ISR nesting */
static uint32_t nest_depth;
static uint32_t nest_start[NEST_MAX];
static uint32_t nest_child[NEST_MAX];
static uint8_t  nest_exc[NEST_MAX];

static trace_isr_stat_t isr_stat[TRACE_EXC_SLOTS];

/* Capture */
static trace_ev_t             buffer[TRACE_EVENTS];
static volatile trace_state_t cap_state = TRACE_IDLE;
static uint32_t               cap_count;
static uint32_t               cap_t0;
static uint32_t               cap_ticks;        /**< Duration in time stamp ticks */
static uint32_t               cap_flags;

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

void trace_init(void)
{
    CPU_SR_ALLOC();

    (void)trace_register_task(&OSIdleTaskTCB, "Idle");
    (void)trace_register_task(&OSTickTaskTCB, "Tick");
#if OS_CFG_STAT_TASK_EN > 0u
    (void)trace_register_task(&OSStatTaskTCB, "Stat");
#endif
#if OS_CFG_TMR_EN > 0u
    (void)trace_register_task(&OSTmrTaskTCB, "Timer");
#endif

    CPU_CRITICAL_ENTER();
    sw_ts     = ts_now();
    cur_id    = task_id(OSTCBCurPtr);
    OS_AppTaskSwHookPtr   = task_switch_hook;
    OS_AppTimeTickHookPtr = tick_hook;
    CPU_CRITICAL_EXIT();
}

uint8_t trace_register_task(OS_TCB *tcb, const char *label)
{
    OS_ERR  err;
    uint8_t id = 0U;
    CPU_SR_ALLOC();

    if(tcb == (OS_TCB *)0)
    {
        return 0U;
    }

    CPU_CRITICAL_ENTER();
    if(task_count < TRACE_MAX_TASKS)
    {
        id = task_count++;
        task_tcb[id]   = tcb;
        task_label[id] = label;
    }
    CPU_CRITICAL_EXIT();

    if(id != 0U)
    {
        OSTaskRegSet(tcb, (OS_REG_ID)0, (OS_REG)id, &err);
    }

    return id;
}

const char *trace_task_label(uint8_t id)
{
    if((id == 0U) || (id >= TRACE_MAX_TASKS) || (task_label[id] == (const char *)0))
    {
        return "?";
    }
    return task_label[id];
}

OS_TCB *trace_task_tcb(uint8_t id)
{
    return (id < TRACE_MAX_TASKS) ? task_tcb[id] : (OS_TCB *)0;
}

/* ---- ISR hooks ---------------------------------------------------------------- */

void trace_isr_enter(void)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();

    uint32_t now = ts_now();
    uint32_t d   = nest_depth;
    uint8_t  exc = (uint8_t)(__get_IPSR() & 0xFFU);

    if(d < NEST_MAX)
    {
        nest_start[d] = now;
        nest_child[d] = 0U;
        nest_exc[d]   = exc;
    }
    nest_depth = d + 1U;

    record(TR_ISR_IN, exc, (uint16_t)(d + 1U), now);

    __set_PRIMASK(primask);
}

void trace_isr_exit(void)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();

    uint32_t now = ts_now();

    if(nest_depth != 0U)
    {
        uint32_t d = --nest_depth;

        if(d < NEST_MAX)
        {
            uint32_t dur  = now - nest_start[d];
            uint32_t excl = dur - nest_child[d];
            uint8_t  exc  = nest_exc[d];

            if(d > 0U)
            {
                if(d - 1U < NEST_MAX)
                {
                    nest_child[d - 1U] += dur;
                }
            } else
            {
                isr_total += dur;
            }

            if(exc < TRACE_EXC_SLOTS)
            {
                trace_isr_stat_t *st = &isr_stat[exc];
                st->count++;
                st->total += excl;
                if(dur > st->max)
                {
                    st->max = dur;
                }
            }
            record(TR_ISR_OUT, exc, 0U, now);
        }
    }

    __set_PRIMASK(primask);
}

void trace_dma(bool on, uint8_t channel)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    record(on ? (uint8_t)TR_DMA_ON : (uint8_t)TR_DMA_OFF, channel, 0U, ts_now());
    __set_PRIMASK(primask);
}

void trace_flash(bool on, uint8_t command)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    record(on ? (uint8_t)TR_FLASH_ON : (uint8_t)TR_FLASH_OFF, command, 0U, ts_now());
    __set_PRIMASK(primask);
}

/* An armed capture starts now (called with interrupts disabled) */
static void start_triggered(uint32_t now)
{
    cap_t0    = now;
    cap_count = 0U;
    cap_state = TRACE_RUNNING;
    /* Who was running when the capture started (the Gantt needs it) */
    record(TR_TASK, task_id(OSTCBCurPtr), task_id(OSTCBCurPtr), now);
    record(TR_MARK, (uint8_t)MARK_TRIGGER, (uint16_t)nest_depth, now);
}

void trace_mark(trace_mark_t mark, uint16_t arg)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    if((mark == MARK_PIN_CHECK) && (cap_state == TRACE_ARMED) && ((cap_flags & TRACE_F_ON_PIN) != 0U))
    {
        start_triggered(ts_now());
    }
    record(TR_MARK, (uint8_t)mark, arg, ts_now());
    __set_PRIMASK(primask);
}

void trace_sleep(uint32_t t0, uint32_t t1)
{
    /* Called by the idle hook with PRIMASK set */
    sleep_total += (uint32_t)(t1 - t0);
    wakeups++;
    if((cap_flags & TRACE_F_LITE) == 0U)
    {
        record(TR_SLEEP, 0U, 0U, t0);
        record(TR_WAKE, 0U, 0U, t1);
    }
}

void trace_card_trigger(void)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();

    if((cap_state == TRACE_ARMED) && ((cap_flags & TRACE_F_ON_CARD) != 0U))
    {
        start_triggered(ts_now());
    }
    record(TR_MARK, (uint8_t)MARK_CARD_START, 0U, ts_now());

    __set_PRIMASK(primask);
}

/* ---- accounting ------------------------------------------------------------- */

void trace_totals(trace_totals_t *out)
{
    CPU_SR_ALLOC();

    if(out == (trace_totals_t *)0)
    {
        return;
    }

    CPU_CRITICAL_ENTER();
    {
        uint32_t now   = ts_now();
        uint32_t slice = now - sw_ts;
        uint32_t isr   = (uint32_t)(isr_total - isr_at_sw);

        for(uint8_t i = 0; i < TRACE_MAX_TASKS; i++)
        {
            out->task[i] = task_total[i];
        }
        /* The slice of the running task (the caller) up to now */
        if(cur_id < TRACE_MAX_TASKS)
        {
            out->task[cur_id] += (uint32_t)(slice - isr);
        }
        out->time     = time_base + slice;
        out->sleep    = sleep_total;
        out->isr      = isr_total;
        out->switches = switches;
        out->wakeups  = wakeups;
    }
    CPU_CRITICAL_EXIT();
}

void trace_isr_stat(uint8_t exc, trace_isr_stat_t *out)
{
    CPU_SR_ALLOC();

    if((out == (trace_isr_stat_t *)0) || (exc >= TRACE_EXC_SLOTS))
    {
        return;
    }
    CPU_CRITICAL_ENTER();
    *out = isr_stat[exc];
    CPU_CRITICAL_EXIT();
}

/* ---- capture ------------------------------------------------------------------ */

bool trace_start(uint32_t ms, uint32_t flags)
{
    bool ok = false;
    CPU_SR_ALLOC();

    if(ms == 0U)
    {
        ms = 1U;
    }
    if(ms > 60000U)
    {
        ms = 60000U;
    }

    CPU_CRITICAL_ENTER();
    if((cap_state == TRACE_IDLE) || (cap_state == TRACE_DONE))
    {
        uint32_t now = ts_now();

        cap_ticks = ms * (ts_hz() / 1000U);
        cap_flags = flags;
        cap_count = 0U;
        cap_t0    = now;

        if((flags & (TRACE_F_ON_CARD | TRACE_F_ON_PIN)) != 0U)
        {
            cap_state = TRACE_ARMED;
        } else
        {
            cap_state = TRACE_RUNNING;
            record(TR_TASK, cur_id, cur_id, now);   /* the task running now (the console) */
        }
        ok = true;
    }
    CPU_CRITICAL_EXIT();

    return ok;
}

void trace_stop(void)
{
    CPU_SR_ALLOC();

    CPU_CRITICAL_ENTER();
    if((cap_state == TRACE_RUNNING) || (cap_state == TRACE_ARMED))
    {
        cap_state = (cap_count != 0U) ? TRACE_DONE : TRACE_IDLE;
    }
    CPU_CRITICAL_EXIT();
}

void trace_release(void)
{
    CPU_SR_ALLOC();

    CPU_CRITICAL_ENTER();
    if(cap_state == TRACE_DONE)
    {
        cap_state = TRACE_IDLE;
        cap_count = 0U;
    }
    CPU_CRITICAL_EXIT();
}

trace_state_t trace_state(void)
{
    return cap_state;
}

uint32_t trace_events(const trace_ev_t **events)
{
    if(events != (const trace_ev_t **)0)
    {
        *events = buffer;
    }
    return (cap_state == TRACE_DONE) ? cap_count : 0U;
}

uint32_t trace_flags(void)
{
    return cap_flags;
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

/**
 * @brief Task id stored in the TCB (0 if the task was not registered).
 */
static uint8_t task_id(const OS_TCB *tcb)
{
    if(tcb == (const OS_TCB *)0)
    {
        return 0U;
    }
    OS_REG id = tcb->RegTbl[0];
    return (id < TRACE_MAX_TASKS) ? (uint8_t)id : 0U;
}

/**
 * @brief Adds an event to the capture (interrupts disabled by the caller).
 */
static void record(uint8_t type, uint8_t id, uint16_t arg, uint32_t now)
{
    uint32_t i;

    if(cap_state != TRACE_RUNNING)
    {
        return;
    }

    if((cap_flags & TRACE_F_LITE) != 0U)
    {
        /* Lite: the 400 Hz display refresh and the 1 kHz tick fill the
         * buffer without saying much about the application */
        if((type == (uint8_t)TR_TICK) ||
           (((type == (uint8_t)TR_ISR_IN) || (type == (uint8_t)TR_ISR_OUT)) && (id == EXC_PIT0)))
        {
            return;
        }
    }

    i = cap_count;
    if((i >= TRACE_EVENTS) || ((uint32_t)(now - cap_t0) > cap_ticks))
    {
        cap_state = TRACE_DONE;
        return;
    }

    buffer[i].ts   = now;
    buffer[i].type = type;
    buffer[i].id   = id;
    buffer[i].arg  = arg;
    cap_count = i + 1U;
}

/**
 * @brief uC/OS-III task switch hook (inside PendSV, interrupts disabled).
 *        OSTCBCurPtr leaves the CPU, OSTCBHighRdyPtr gets it.
 */
static void task_switch_hook(void)
{
    uint32_t now   = ts_now();
    uint8_t  id_in = task_id(OSTCBHighRdyPtr);

    debug_tp_task_switch(OSTCBHighRdyPtr);

    if(started)
    {
        uint32_t slice = now - sw_ts;
        uint32_t isr   = (uint32_t)(isr_total - isr_at_sw);

        if(cur_id < TRACE_MAX_TASKS)
        {
            task_total[cur_id] += (uint32_t)(slice - isr);
        }
        time_base += slice;
    }
    started   = true;
    sw_ts     = now;
    isr_at_sw = isr_total;

    if(id_in != cur_id)
    {
        switches++;
        record(TR_TASK, id_in, cur_id, now);
    }
    cur_id = id_in;
}

/**
 * @brief OS tick hook (inside the SysTick ISR, called by OSTimeTick()).
 */
static void tick_hook(void)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    record(TR_TICK, 0U, 0U, ts_now());
    __set_PRIMASK(primask);
}
