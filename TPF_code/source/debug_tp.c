/***************************************************************************//**
  @file     debug_tp.c
  @brief    Test points and CPU usage measurement
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "debug_tp.h"
#include <os.h>

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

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
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

void debug_tp_INIT(void)
{
    gpioMode(PIN_TP_ISR, OUTPUT);
    gpioMode(PIN_TP_CPU, OUTPUT);
    gpioWrite(PIN_TP_ISR, LOW);
    gpioWrite(PIN_TP_CPU, HIGH);

#if DEBUG_TP_ENABLE && (OS_CFG_APP_HOOKS_EN > 0u)
    {
        CPU_SR_ALLOC();
        CPU_CRITICAL_ENTER();
        OS_AppTaskSwHookPtr = task_switch_hook;
        CPU_CRITICAL_EXIT();
    }
#endif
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

#if DEBUG_TP_ENABLE && (OS_CFG_APP_HOOKS_EN > 0u)
static void task_switch_hook(void)
{
    /* OSTCBHighRdyPtr is the task that is about to run */
    debug_tp_task_busy = (OSTCBHighRdyPtr != &OSIdleTaskTCB);

    if(debug_tp_task_busy || (debug_tp_isr_depth != 0U))
    {
        DEBUG_TP_SET(PIN_TP_CPU);
    } else
    {
        DEBUG_TP_CLR(PIN_TP_CPU);
    }
}
#endif
