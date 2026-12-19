/***************************************************************************//**
  @file     isr_os.h
  @brief    Prologue/epilogue for interrupt handlers that call uC/OS-III services
 ******************************************************************************/

#ifndef ISR_OS_H_
#define ISR_OS_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <os.h>
#include "debug_tp.h"
#include "trace.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

/**
 * @brief First statement of a kernel-aware ISR
 */
#define ISR_OS_ENTER()                  \
    do {                                \
        CPU_SR_ALLOC();                 \
        CPU_CRITICAL_ENTER();           \
        OSIntEnter();                   \
        CPU_CRITICAL_EXIT();            \
        debug_tp_isr_enter();           \
        trace_isr_enter();              \
    } while (0)

/**
 * @brief Last statement of a kernel-aware ISR
 */
#define ISR_OS_EXIT()                   \
    do {                                \
        trace_isr_exit();               \
        debug_tp_isr_exit();            \
        OSIntExit();                    \
    } while (0)

/**
 * @brief Prologue/epilogue of a short ISR that never calls the OS (uC/OS-III manual, section 9-3)
 */
#define ISR_SHORT_ENTER()   do { debug_tp_isr_enter(); trace_isr_enter(); } while (0)
#define ISR_SHORT_EXIT()    do { trace_isr_exit(); debug_tp_isr_exit(); } while (0)

#endif /* ISR_OS_H_ */
