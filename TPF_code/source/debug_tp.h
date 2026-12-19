/***************************************************************************//**
  @file     debug_tp.h
  @brief    Test points and CPU usage measurement
  @details  Scope test points (pins in board.h):
              - TP_ISR: high while any instrumented ISR is running.
              - TP_CPU: high while the CPU is busy, i.e. an ISR is running OR
                the running task is not the OS idle task. Its duty cycle on
                the scope is the CPU usage.
              - TP_APP / TP_VIS (or any task registered with
                debug_tp_register_task()): high while that task is the
                running task. An ISR that preempts the task does not lower it
                (look at TP_ISR for that).
              - TP_DMA: high while a DMA transfer marked with debug_tp is in
                progress (driven by the DMA driver).
              - TP8..TP10 (spares): outputs at low level, free for debugging
                with debug_tp_set()/debug_tp_clear().
            TP_CPU and the task test points are driven by the uC/OS-III task
            switch hook (OS_AppTaskSwHookPtr, installed by trace.c since
            iteration 6), which runs inside PendSV on every context switch.
            Iteration 6: with WFI in the idle task the OS statistic task can
            no longer measure the CPU usage (it counts idle loops, and now
            the idle task sleeps); the "CPu" screen shows the load measured
            with time stamps (power.c / trace.c). TP_CPU stays valid.
 ******************************************************************************/

#ifndef DEBUG_TP_H_
#define DEBUG_TP_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>
#include <os.h>
#include "hardware.h"
#include "board.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

/** 1: test points active. 0: the inline functions are empty (zero overhead). */
#ifndef DEBUG_TP_ENABLE
#define DEBUG_TP_ENABLE     1
#endif

/** Maximum number of tasks with their own test point */
#define DEBUG_TP_MAX_TASKS  4U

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
 * @brief Gives a task its own test point (high while the task runs).
 * @note  Call before the task is created (the TCB only has to exist).
 * @return false if the table is full or the arguments are invalid.
 */
bool debug_tp_register_task(const OS_TCB *tcb, pin_t pin);

/**
 * @brief Updates TP_CPU and the task test points on a context switch.
 * @param next Task about to run (OSTCBHighRdyPtr).
 * @note  Called by the task switch hook of trace.c (inside PendSV).
 */
void debug_tp_task_switch(const OS_TCB *next);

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
 * INLINE FUNCTIONS
 ******************************************************************************/

/**
 * @brief Marks the start of an ISR (see isr_os.h). Nesting safe: a higher
 *        priority ISR that preempts this read-modify-write restores the
 *        counter before returning.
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

/**
 * @brief TP_DMA high: a marked DMA transfer started (called by the DMA driver).
 */
static inline void debug_tp_dma_begin(void)
{
#if DEBUG_TP_ENABLE
    DEBUG_TP_SET(PIN_TP_DMA);
#endif
}

/**
 * @brief TP_DMA low: the marked DMA transfer ended (called by the DMA driver).
 */
static inline void debug_tp_dma_end(void)
{
#if DEBUG_TP_ENABLE
    DEBUG_TP_CLR(PIN_TP_DMA);
#endif
}

/**
 * @brief Free use of a test point (spares). Single store: ISR safe.
 */
static inline void debug_tp_set(pin_t pin)
{
#if DEBUG_TP_ENABLE
    DEBUG_TP_SET(pin);
#else
    (void)pin;
#endif
}

static inline void debug_tp_clear(pin_t pin)
{
#if DEBUG_TP_ENABLE
    DEBUG_TP_CLR(pin);
#else
    (void)pin;
#endif
}

#endif /* DEBUG_TP_H_ */
