/***************************************************************************//**
  @file     blackbox.h
  @brief    Reset cause and "black box" (iteration 6)
  @details  What happened before the last reset, kept in RAM that the
            start-up code neither copies nor zeroes (section .noinit). It
            survives every reset except a power cut, and it never touches the
            flash: the administrator reads it over the console.

            Sources of a record:
              - CPU faults: own HardFault, MemManage, BusFault and UsageFault
                handlers save the registers the core stacked (R0-R3, R12, LR,
                PC, xPSR), the fault status registers (CFSR, HFSR, MMFAR,
                BFAR) and the running task, then reset the MCU (or stop at a
                breakpoint if a debugger is connected).
              - Watchdog "breadcrumb": the WDOG interrupt ~5 us before the
                watchdog reset saves where the CPU was stuck (PC, LR, task,
                or the ISR that never returned).
              - Supervisor (monitor.c): a task that did not check in saves
                its name, how long it has been silent, and what kernel object
                it is waiting on.
              - Console: a requested reset.
            At start-up bb_boot() reads the reset cause (RCM_SRS0/SRS1),
            counts the boots since power-on, matches the cause with the
            record of the previous boot, and runs the watchdog test of the
            self-test (POST) after a power-on reset.
 ******************************************************************************/

#ifndef BLACKBOX_H_
#define BLACKBOX_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>
#include <os.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

/** 1: after a power-on reset, check that the watchdog really resets the MCU
 *  (costs one extra reset of ~10 ms at power-on). */
#ifndef BB_WDOG_TEST_AT_POR
#define BB_WDOG_TEST_AT_POR     1
#endif

#define BB_NAME_LEN             12U

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

typedef enum
{
    BB_NONE = 0,
    BB_HARDFAULT,       /**< HardFault (also an escalated fault) */
    BB_MEMMANAGE,       /**< MemManage fault */
    BB_BUSFAULT,        /**< BusFault (e.g. a peripheral without clock) */
    BB_USAGEFAULT,      /**< UsageFault (undefined instruction, division by zero, ...) */
    BB_WDOG_IRQ,        /**< Watchdog breadcrumb */
    BB_TASK_HUNG,       /**< The supervisor found a task that stopped checking in */
    BB_NMI,             /**< Non-maskable interrupt (PTA4 / SW3 before it became a GPIO) */
    BB_MANUAL           /**< Reset requested from the console */
} bb_type_t;

/** One record (fault, hang or breadcrumb) */
typedef struct
{
    uint32_t magic;             /**< BB_RECORD_MAGIC if the record is valid */
    uint32_t boot;              /**< Boot number (since power-on) when it was written */
    uint8_t  type;              /**< bb_type_t */
    uint8_t  task_id;           /**< Trace id of the task (running, or hung) */
    uint8_t  task_prio;
    uint8_t  exc;               /**< Exception active when it happened (0: a task was running) */
    bool     frame_ok;          /**< r[] holds a valid exception frame */
    uint8_t  pend_on;           /**< BB_TASK_HUNG: OS_TASK_PEND_ON_xxx */
    uint8_t  task_state;        /**< BB_TASK_HUNG: OS_TASK_STATE_xxx */
    uint8_t  reserved;
    uint32_t r[8];              /**< Stacked R0, R1, R2, R3, R12, LR, PC, xPSR */
    uint32_t exc_return;        /**< EXC_RETURN of the handler (which stack, FPU frame) */
    uint32_t sp;                /**< Stack pointer of the interrupted code */
    uint32_t cfsr;              /**< Configurable Fault Status (MMFSR | BFSR << 8 | UFSR << 16) */
    uint32_t hfsr;
    uint32_t mmfar;
    uint32_t bfar;
    uint32_t tick;              /**< OS ticks (ms) since start-up */
    uint32_t age_ms;            /**< BB_TASK_HUNG: time since its last check-in */
    uint32_t stack[8];          /**< Words above the frame (return addresses of the callers?) */
    char     task[BB_NAME_LEN]; /**< Task name */
    char     object[BB_NAME_LEN + 4U];  /**< BB_TASK_HUNG: name of the object it waits on */
} bb_record_t;

/** What bb_boot() found */
typedef struct
{
    uint8_t  srs0;              /**< RCM_SRS0 of this reset */
    uint8_t  srs1;              /**< RCM_SRS1 */
    uint8_t  cold_srs0;         /**< Cause of the power-on reset that ran the watchdog test */
    uint8_t  cold_srs1;
    uint32_t boot;              /**< Boots since power-on (1 = this is the first) */
    uint32_t wdog_resets;       /**< Watchdog resets since power-on (the test excluded) */
    uint32_t fault_resets;      /**< Resets after a CPU fault since power-on */
    uint32_t hung_resets;       /**< Resets after a hung task since power-on */
    bool     wdog_tested;       /**< The watchdog test ran in this power cycle */
    bool     wdog_test_ok;      /**< ... and the watchdog did reset the MCU */
    bool     abnormal;          /**< This boot follows a fault, a hang or a watchdog time-out */
    bool     noinit_ok;         /**< The .noinit section survived the reset (checked at start-up) */
    const bb_record_t *fault;   /**< Last fault/hang record (NULL: none), maybe from an older boot */
    const bb_record_t *crumb;   /**< Watchdog breadcrumb of the previous boot (NULL: none) */
} bb_info_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Start-up: reset cause, boot counter, watchdog test (it may reset
 *        the MCU and come back here). Call first in main(), after hw_Init().
 */
void bb_boot(void);

/**
 * @brief Results of bb_boot() and the records.
 */
const bb_info_t *bb_info(void);

/**
 * @brief Enables the separate MemManage/BusFault/UsageFault handlers (more
 *        precise than one HardFault). Call once at start-up.
 */
void bb_enable_fault_handlers(void);

/**
 * @brief Supervisor: saves the record of a hung task (the reset follows).
 */
void bb_task_hung(OS_TCB *tcb, uint8_t task_id, uint32_t age_ms);

/**
 * @brief Console: saves a BB_MANUAL record and resets the MCU.
 */
void bb_reset(void) __attribute__((noreturn));

/**
 * @brief true if this boot follows a reset requested from the console.
 */
bool bb_was_manual(void);

/**
 * @brief Forgets the records (console).
 */
void bb_clear(void);

/**
 * @brief Text of a record type and of a reset cause (for the console).
 */
const char *bb_type_name(uint8_t type);

#endif /* BLACKBOX_H_ */
