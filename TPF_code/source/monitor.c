/***************************************************************************//**
  @file     monitor.c
  @brief    Supervisor: per-task watchdog and periodic measurements (iteration 6)
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "monitor.h"
#include "wdog.h"
#include "blackbox.h"
#include "power.h"
#include "console.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define MS_TO_TICKS(ms)     ((OS_TICK)((((ms) * (uint32_t)OSCfg_TickRate_Hz) + 999U) / 1000U))
#define TICKS_TO_MS(t)      ((uint32_t)(((uint64_t)(t) * 1000U) / (uint32_t)OSCfg_TickRate_Hz))

#define WINDOW_PERIODS      (1000U / MONITOR_PERIOD_MS)     /**< Load window: one second */

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

typedef struct
{
    OS_TCB           *tcb;
    uint8_t           trace_id;
    OS_TICK           deadline;     /**< In ticks */
    volatile OS_TICK  last;         /**< Last check-in (written by the task) */
} sup_entry_t;

static sup_entry_t sup[SUP_COUNT];
static bool        hung_reported;

static const char * const names[SUP_COUNT] = { "App", "Vis", "Consola" };

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

void sup_register(sup_id_t id, OS_TCB *tcb, uint8_t trace_id, uint32_t deadline_ms)
{
    OS_ERR err;

    if(id >= SUP_COUNT)
    {
        return;
    }
    sup[id].trace_id = trace_id;
    sup[id].deadline = MS_TO_TICKS(deadline_ms);
    sup[id].last     = OSTimeGet(&err);
    sup[id].tcb      = tcb;             /* last: from now on it is supervised */
}

void sup_checkin(sup_id_t id)
{
    OS_ERR err;

    if(id < SUP_COUNT)
    {
        sup[id].last = OSTimeGet(&err);
    }
}

uint32_t sup_silence_ms(sup_id_t id)
{
    OS_ERR err;

    if((id >= SUP_COUNT) || (sup[id].tcb == (OS_TCB *)0))
    {
        return 0U;
    }
    return TICKS_TO_MS((OS_TICK)(OSTimeGet(&err) - sup[id].last));
}

const char *sup_name(sup_id_t id)
{
    return (id < SUP_COUNT) ? names[id] : "?";
}

void monitor_start_watchdog(void)
{
    wdog_enable(MONITOR_WDOG_MS, true, true);   /* breadcrumb on, locked until the next reset */
    wdog_refresh();
}

void Monitor_Task(void *p_arg)
{
    OS_ERR   err;
    uint32_t periods = 0U;

    (void)p_arg;

    while(1)
    {
        OSTimeDly(MS_TO_TICKS(MONITOR_PERIOD_MS), OS_OPT_TIME_DLY, &err);

        /* ---- Supervision ---- */
        OS_TICK now     = OSTimeGet(&err);
        bool    overdue = false;
        int8_t  late    = -1;

        for(uint8_t i = 0; i < SUP_COUNT; i++)
        {
            if((sup[i].tcb != (OS_TCB *)0) && ((OS_TICK)(now - sup[i].last) > sup[i].deadline))
            {
                overdue = true;
            }
        }
        if(overdue)
        {
            /* Somebody crossed its deadline. Every task silent for a while is
             * a suspect; the one with the highest priority is the cause (it
             * starves the ones below it). */
            for(uint8_t i = 0; i < SUP_COUNT; i++)
            {
                if((sup[i].tcb != (OS_TCB *)0) &&
                   ((OS_TICK)(now - sup[i].last) > MS_TO_TICKS(SUP_SUSPECT_MS)) &&
                   ((late < 0) || (sup[i].tcb->Prio < sup[late].tcb->Prio)))
                {
                    late = (int8_t)i;
                }
            }
        }

        if(late < 0)
        {
            wdog_refresh();
        } else if(!hung_reported)
        {
            uint32_t age = TICKS_TO_MS((OS_TICK)(now - sup[late].last));

            hung_reported = true;
            bb_task_hung(sup[late].tcb, sup[late].trace_id, age);
            console_event(CON_EV_TASK_HUNG, (uint8_t)late, (uint8_t)((age > 25500U) ? 255U : (age / 100U)));
            /* No more refreshes: the watchdog resets the MCU */
        } else
        {
            /* waiting for the reset */
        }

        /* ---- CPU load window ---- */
        if(++periods >= WINDOW_PERIODS)
        {
            periods = 0U;
            power_update();
        }
    }
}
