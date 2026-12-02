/***************************************************************************//**
  @file     debug_tp.h
  @brief    Test points and CPU usage measurement
  @details  Two scope test points:
              - TP_ISR (PTB23): high while any instrumented ISR is running.
              - TP_CPU (PTC9):  high while the CPU is busy, i.e. an ISR is
                running OR the running task is not the OS idle task. Its duty
                cycle on the scope is the CPU usage.
            TP_CPU is driven by the uC/OS-III task switch hook
            (OS_AppTaskSwHookPtr), which runs inside PendSV on every context
            switch. The OS statistic task gives the same figure in software
            (OSStatTaskCPUUsage), which is shown in the admin menu ("CPu").
 ******************************************************************************/

#ifndef DEBUG_TP_H_
#define DEBUG_TP_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>
#include "hardware.h"
#include "board.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

/** 1: test points active. 0: the inline functions are empty (zero overhead). */
#ifndef DEBUG_TP_ENABLE
#define DEBUG_TP_ENABLE     1
#endif

/* Direct register access: one store, no function call, no table lookup */
#define DEBUG_TP_GPIO(pin)  ((GPIO_Type *)(GPIOA_BASE + 0x40UL * (uint32_t)PIN2PORT(pin)))
#define DEBUG_TP_SET(pin)   (DEBUG_TP_GPIO(pin)->PSOR = (1UL << PIN2NUM(pin)))
#define DEBUG_TP_CLR(pin)   (DEBUG_TP_GPIO(pin)->PCOR = (1UL << PIN2NUM(pin)))

/*******************************************************************************
 * VARIABLE PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

extern volatile uint32_t debug_tp_isr_depth;   /**< Instrumented ISR nesting level */
extern volatile bool     debug_tp_task_busy;   /**< Running task is not the idle task */

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Configures the test point pins and installs the OS task switch hook.
 * @note  Call once from the start task, after OSInit().
 */
void debug_tp_INIT(void);

/**
 * @brief CPU usage measured by the uC/OS-III statistic task.
 * @return Usage in hundredths of a percent (0..10000).
 */
uint16_t debug_tp_cpu_usage(void);

/**
 * @brief Peak CPU usage measured by the statistic task (0..10000).
 */
uint16_t debug_tp_cpu_usage_max(void);

/*******************************************************************************
 * INLINE FUNCTIONS (called from every ISR, see isr_os.h)
 ******************************************************************************/

/**
 * @brief Marks the start of an ISR. Nesting safe: a higher priority ISR that
 *        preempts this read-modify-write restores the counter before returning.
 */
static inline void debug_tp_isr_enter(void)
{
#if DEBUG_TP_ENABLE
    debug_tp_isr_depth++;
    DEBUG_TP_SET(PIN_TP_ISR);
    DEBUG_TP_SET(PIN_TP_CPU);
#endif
}

/**
 * @brief Marks the end of an ISR.
 */
static inline void debug_tp_isr_exit(void)
{
#if DEBUG_TP_ENABLE
    if(--debug_tp_isr_depth == 0U)
    {
        DEBUG_TP_CLR(PIN_TP_ISR);
        if(!debug_tp_task_busy)
        {
            DEBUG_TP_CLR(PIN_TP_CPU);
        }
    }
#endif
}

#endif /* DEBUG_TP_H_ */
