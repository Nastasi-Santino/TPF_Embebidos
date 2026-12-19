/***************************************************************************//**
  @file     trace.h
  @brief    Execution trace and CPU accounting (iteration 6)
  @details  Two things, both fed by the same hooks:

            1. ACCOUNTING (always on): how long each task, each interrupt and
               the sleeping core (WFI) used the CPU, with the free-running
               PIT time stamps (timestamp.h). The monitor turns it into the
               CPU load of the last second; the console shows it per task
               and per interrupt ("tareas", "isr").

            2. TRACE (on demand, console "traza"): every context switch,
               interrupt entry/exit, OS tick, DMA transfer, flash command and
               sleep period is recorded with its time stamp in a RAM buffer
               of TRACE_EVENTS events (8 bytes each), then dumped through the
               console. tools/trace_gantt.py draws the real Gantt chart of
               the system (tasks, ISRs, DMA, flash, sleep).

            Where the events come from:
              - context switch: uC/OS-III task switch hook (inside PendSV,
                interrupts disabled), installed by trace_init();
              - ISRs: ISR_OS_ENTER/EXIT and ISR_SHORT_ENTER/EXIT (isr_os.h);
                the exception number comes from IPSR, so no ISR needs an id;
              - OS tick: tick hook (the port's SysTick handler is not
                instrumented; the tick is a mark);
              - DMA: the DMA driver (start of a matrix frame, end in its ISR);
              - flash: the flash driver (command launch, end in its ISR);
              - sleep: the idle hook (power.c).
            Tasks are identified by a small number stored in the first task
            specific register of each TCB (RegTbl[0], OSTaskRegSet()), so the
            hook finds it in O(1).

            Overhead: one 32-bit PIT read and a few adds per event (about
            30 cycles at -O2 per ISR entry/exit and per context switch).
 ******************************************************************************/

#ifndef TRACE_H_
#define TRACE_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>
#include <os.h>
#include "timestamp.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#ifndef TRACE_EVENTS
#define TRACE_EVENTS        6144U   /**< 48 KB: ~0.9 s of everything, ~3 s in "lite" mode */
#endif

#define TRACE_MAX_TASKS     12U     /**< Task ids 1..11 (0 = not registered) */
#define TRACE_EXC_SLOTS     112U    /**< Exception numbers 0..111 (16 + IRQ 0..95) */

/* trace_start() flags */
#define TRACE_F_LITE        0x01U   /**< Leave out the display ISR, the OS tick and sleep events */
#define TRACE_F_ON_CARD     0x02U   /**< Armed: start when the next card swipe begins */
#define TRACE_F_ON_PIN      0x04U   /**< Armed: start when the next PIN check (PBKDF2) begins */

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

typedef enum
{
    TR_NONE = 0,
    TR_TASK,        /**< Context switch. id: task in, arg: task out */
    TR_ISR_IN,      /**< ISR entry. id: exception number, arg: nesting level */
    TR_ISR_OUT,     /**< ISR exit. id: exception number */
    TR_TICK,        /**< OS tick (inside the SysTick ISR) */
    TR_DMA_ON,      /**< DMA transfer started. id: channel */
    TR_DMA_OFF,     /**< DMA transfer finished. id: channel */
    TR_FLASH_ON,    /**< FTFE command launched. id: command */
    TR_FLASH_OFF,   /**< FTFE command finished */
    TR_SLEEP,       /**< The core entered WFI */
    TR_WAKE,        /**< The core left WFI */
    TR_MARK         /**< Application mark. id: trace_mark_t, arg: data */
} trace_type_t;

/** Application marks (TR_MARK) */
typedef enum
{
    MARK_CARD_START = 1,    /**< A card swipe begins (card reader ISR) */
    MARK_CARD_READ,         /**< The application decoded a swipe */
    MARK_PIN_CHECK,         /**< PIN verification starts (PBKDF2) */
    MARK_PIN_DONE,          /**< PIN verification ends. arg: 1 match */
    MARK_ACCESS,            /**< Access granted. arg: floor */
    MARK_DENIED,            /**< Access refused */
    MARK_TRIGGER            /**< Capture started by a trigger */
} trace_mark_t;

/** One event (8 bytes) */
typedef struct
{
    uint32_t ts;            /**< Time stamp (timestamp.h ticks) */
    uint8_t  type;          /**< trace_type_t */
    uint8_t  id;
    uint16_t arg;
} trace_ev_t;

typedef enum
{
    TRACE_IDLE = 0,         /**< Nothing recorded yet / buffer released */
    TRACE_ARMED,            /**< Waiting for the trigger */
    TRACE_RUNNING,          /**< Recording */
    TRACE_DONE              /**< Buffer full or time elapsed: ready to dump */
} trace_state_t;

/** Totals since start-up (ticks of timestamp.h, 64 bits) */
typedef struct
{
    uint64_t time;                      /**< Elapsed time */
    uint64_t sleep;                     /**< Core sleeping (WFI) */
    uint64_t isr;                       /**< Instrumented ISRs (outermost level, nesting included) */
    uint64_t task[TRACE_MAX_TASKS];     /**< Each task, ISR time excluded (task[0]: unregistered) */
    uint32_t switches;                  /**< Context switches */
    uint32_t wakeups;                   /**< WFI exits */
} trace_totals_t;

/** Statistics of one exception number */
typedef struct
{
    uint32_t count;
    uint64_t total;                     /**< Exclusive time (nested ISRs excluded) */
    uint32_t max;                       /**< Longest single run (nested ISRs included) */
} trace_isr_stat_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Installs the task switch and tick hooks (call after OSInit(), with
 *        ts_init() done) and registers the OS's own tasks.
 */
void trace_init(void);

/**
 * @brief Gives a task its id (call after OSTaskCreate(), before it runs).
 * @param label Short name for the console and the Gantt chart.
 * @return The id (1..TRACE_MAX_TASKS-1), 0 if the table is full.
 */
uint8_t trace_register_task(OS_TCB *tcb, const char *label);

/**
 * @brief Label of a task id ("?" if unknown).
 */
const char *trace_task_label(uint8_t id);

/**
 * @brief TCB of a task id (NULL if unknown).
 */
OS_TCB *trace_task_tcb(uint8_t id);

/* ---- hooks (called by isr_os.h, the drivers and power.c) ------------------ */

void trace_isr_enter(void);
void trace_isr_exit(void);
void trace_dma(bool on, uint8_t channel);
void trace_flash(bool on, uint8_t command);
void trace_mark(trace_mark_t mark, uint16_t arg);

/**
 * @brief Sleeping period [t0, t1] (idle hook, interrupts disabled).
 */
void trace_sleep(uint32_t t0, uint32_t t1);

/**
 * @brief Start of a card swipe: triggers an armed capture (card reader ISR).
 */
void trace_card_trigger(void);

/* ---- accounting ------------------------------------------------------------ */

/**
 * @brief Consistent copy of the totals (task level).
 */
void trace_totals(trace_totals_t *out);

/**
 * @brief Statistics of one exception number (task level).
 */
void trace_isr_stat(uint8_t exc, trace_isr_stat_t *out);

/* ---- capture --------------------------------------------------------------- */

/**
 * @brief Starts (or arms, TRACE_F_ON_CARD / TRACE_F_ON_PIN) a capture of `ms` milliseconds.
 * @return false if a capture is already armed or running.
 */
bool trace_start(uint32_t ms, uint32_t flags);

/**
 * @brief Stops a capture (it becomes TRACE_DONE if it recorded something).
 */
void trace_stop(void);

/**
 * @brief Releases the buffer (TRACE_DONE -> TRACE_IDLE).
 */
void trace_release(void);

trace_state_t trace_state(void);

/**
 * @brief The recorded events (valid while TRACE_DONE).
 * @return Number of events.
 */
uint32_t trace_events(const trace_ev_t **events);

/**
 * @brief Flags of the last capture (TRACE_F_xxx).
 */
uint32_t trace_flags(void);

#endif /* TRACE_H_ */
