/***************************************************************************//**
  @file     debug_tp.c
  @brief    Test points and CPU usage measurement
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "debug_tp.h"

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static void output_low(pin_t pin);

#if DEBUG_TP_ENABLE && (OS_CFG_APP_HOOKS_EN > 0u)
/**
 * @brief uC/OS-III task switch hook (runs inside PendSV, interrupts disabled).
 */
static void task_switch_hook(void);
#endif

/*******************************************************************************
 * VARIABLES WITH GLOBAL SCOPE
 ******************************************************************************/

volatile uint32_t debug_tp_isr_depth = 0U;
volatile bool     debug_tp_task_busy = true;   /* the start task is running */

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

/* Tasks with their own test point. Written with interrupts disabled, read by
 * the task switch hook (which also runs with interrupts disabled). */
static const OS_TCB *task_tcb[DEBUG_TP_MAX_TASKS];
static pin_t         task_pin[DEBUG_TP_MAX_TASKS];
static uint8_t       task_count;
static int8_t        task_on = -1;              /**< Entry whose pin is high, -1: none */

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

void debug_tp_INIT(void)
{
    output_low(PIN_TP_ISR);
    output_low(PIN_TP_CPU);
    gpioWrite(PIN_TP_CPU, HIGH);        /* the start task is running */
    output_low(PIN_TP_APP);
    output_low(PIN_TP_VIS);
    output_low(PIN_TP_DMA);

    /* Spares: driven low so the PCB pins never float. A spare that is used
     * as the matrix output (fallback wiring) or as the matrix presence input
     * (WS2812_PIN_FEEDBACK) is left to the ws2812 driver.
     * (Compared at run time: PB, PC... are enum constants, invisible to #if.
     * The compiler folds these conditions.) */
    static const pin_t spares[] = { PIN_TP_SPARE1, PIN_TP_SPARE2, PIN_TP_SPARE3 };

    for(uint8_t i = 0; i < (uint8_t)(sizeof(spares) / sizeof(spares[0])); i++)
    {
#ifdef WS2812_PIN_FEEDBACK
        if(spares[i] == WS2812_PIN_FEEDBACK)
        {
            continue;               /* input of the matrix presence detection */
        }
#endif
        if(spares[i] != PIN_WS2812)
        {
            output_low(spares[i]);
        }
    }

#if DEBUG_TP_ENABLE && (OS_CFG_APP_HOOKS_EN > 0u)
    {
        CPU_SR_ALLOC();
        CPU_CRITICAL_ENTER();
        OS_AppTaskSwHookPtr = task_switch_hook;
        CPU_CRITICAL_EXIT();
    }
#endif
}

bool debug_tp_register_task(const OS_TCB *tcb, pin_t pin)
{
    bool ok = false;

    if(tcb == (const OS_TCB *)0)
    {
        return false;
    }

    CPU_SR_ALLOC();
    CPU_CRITICAL_ENTER();
    if(task_count < DEBUG_TP_MAX_TASKS)
    {
        task_tcb[task_count] = tcb;
        task_pin[task_count] = pin;
        task_count++;
        ok = true;
    }
    CPU_CRITICAL_EXIT();

    return ok;
}

uint16_t debug_tp_cpu_usage(void)
{
#if OS_CFG_STAT_TASK_EN > 0u
    return (uint16_t)OSStatTaskCPUUsage;   /* 16-bit read: atomic */
#else
    return 0U;
#endif
}

uint16_t debug_tp_cpu_usage_max(void)
{
#if OS_CFG_STAT_TASK_EN > 0u
    return (uint16_t)OSStatTaskCPUUsageMax;
#else
    return 0U;
#endif
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

static void output_low(pin_t pin)
{
    gpioMode(pin, OUTPUT);
    gpioWrite(pin, LOW);
}

#if DEBUG_TP_ENABLE && (OS_CFG_APP_HOOKS_EN > 0u)
static void task_switch_hook(void)
{
    /* OSTCBHighRdyPtr is the task that is about to run */
    const OS_TCB *next = OSTCBHighRdyPtr;

    debug_tp_task_busy = (next != &OSIdleTaskTCB);

    if(debug_tp_task_busy || (debug_tp_isr_depth != 0U))
    {
        DEBUG_TP_SET(PIN_TP_CPU);
    } else
    {
        DEBUG_TP_CLR(PIN_TP_CPU);
    }

    /* Per-task test points: lower the one of the task leaving the CPU and
     * raise the one of the task that is about to run (if it has one). */
    if(task_on >= 0)
    {
        DEBUG_TP_CLR(task_pin[task_on]);
        task_on = -1;
    }

    for(uint8_t i = 0; i < task_count; i++)
    {
        if(task_tcb[i] == next)
        {
            DEBUG_TP_SET(task_pin[i]);
            task_on = (int8_t)i;
            break;
        }
    }
}
#endif
