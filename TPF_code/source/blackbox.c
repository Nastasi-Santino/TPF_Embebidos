/***************************************************************************//**
  @file     blackbox.c
  @brief    Reset cause and "black box" (iteration 6)
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "blackbox.h"
#include "wdog.h"
#include "hardware.h"
#include <string.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define NOINIT                  __attribute__((section(".noinit")))

#define NOINIT_MAGIC            0xB1ACB0C5U
#define BB_RECORD_MAGIC         0xF417C0DEU

#define WDTEST_NONE             0U
#define WDTEST_RUNNING          0x7E57D06AU     /**< Set just before the test time-out */
#define WDTEST_DONE             0x7E57D0E5U

#define WDTEST_TIMEOUT_MS       8U              /**< Watchdog time-out of the test */
#define WDTEST_WAIT_MS          100U            /**< If there was no reset after this, it failed */

/* SRAM_L + SRAM_U: where a valid exception frame can be */
#define RAM_START               0x1FFF0000U
#define RAM_END                 0x20030000U

/* CFSR: stacking errors (the frame is not valid) */
#define CFSR_STACK_ERRORS       (SCB_CFSR_MSTKERR_Msk | SCB_CFSR_STKERR_Msk)

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/** Everything that must survive a reset */
typedef struct
{
    uint32_t    magic;
    uint32_t    magic_inv;
    uint32_t    boot;               /**< Boots since power-on */
    uint32_t    wdtest;             /**< WDTEST_xxx */
    uint8_t     cold_srs0;
    uint8_t     cold_srs1;
    uint8_t     wdog_tested;
    uint8_t     wdog_test_ok;
    uint32_t    wdog_resets;
    uint32_t    fault_resets;
    uint32_t    hung_resets;
    uint32_t    manual_boot;        /**< Boot in which the console asked for a reset */
    uint32_t    nmi_count;
    bb_record_t fault;              /**< Last fault or hung task */
    bb_record_t crumb;              /**< Last watchdog breadcrumb */
} noinit_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

/* Called from the naked handlers (assembly): global, never inlined */
void bb_fault_c(uint32_t *frame, uint32_t exc_return, uint32_t type) __attribute__((used, noreturn, noinline));
void bb_crumb_c(uint32_t *frame, uint32_t exc_return) __attribute__((used, noreturn, noinline));

void HardFault_Handler(void);
void MemManage_Handler(void);
void BusFault_Handler(void);
void UsageFault_Handler(void);
void WDOG_EWM_IRQHandler(void);
void NMI_Handler(void);

static bool in_ram(uint32_t address, uint32_t length);
static void copy_name(char *dst, const char *src, uint32_t size);
static void current_task(bb_record_t *r);
static void reset_now(void) __attribute__((noreturn));

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

static NOINIT noinit_t nv;
static bb_info_t info;

/* Bounds of the .noinit section, if the linker script defines them (the
 * MCUXpresso managed scripts and link6.ld do). Weak: 0 if they do not exist. */
extern char _noinit[] __attribute__((weak));
extern char _end_noinit[] __attribute__((weak));

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

void bb_boot(void)
{
    uint8_t srs0 = RCM->SRS0;
    uint8_t srs1 = RCM->SRS1;
    bool    power_on = (srs0 & (RCM_SRS0_POR_MASK | RCM_SRS0_LVD_MASK)) != 0U;
    bool    back_from_test;

    /* After a power-on (or low voltage) reset the RAM holds garbage */
    if(power_on || (nv.magic != NOINIT_MAGIC) || (nv.magic_inv != ~NOINIT_MAGIC))
    {
        memset(&nv, 0, sizeof(nv));
        nv.magic     = NOINIT_MAGIC;
        nv.magic_inv = ~NOINIT_MAGIC;
    }

    back_from_test = (nv.wdtest == WDTEST_RUNNING);

    if(!back_from_test)
    {
        nv.boot++;
    }

    /* ---- Watchdog test (POST): does the WDOG really reset the MCU? ---- */
    if(back_from_test)
    {
        nv.wdtest       = WDTEST_DONE;
        nv.wdog_tested  = 1U;
        nv.wdog_test_ok = ((srs0 & RCM_SRS0_WDOG_MASK) != 0U) ? 1U : 0U;
        wdog_clear_reset_count();       /* RSTCNT counts only real time-outs from now on */
        srs0 = nv.cold_srs0;            /* report the power-on reset, not the test */
        srs1 = nv.cold_srs1;
    } else if(power_on && BB_WDOG_TEST_AT_POR)
    {
        nv.cold_srs0 = srs0;
        nv.cold_srs1 = srs1;
        nv.wdtest    = WDTEST_RUNNING;
        __asm volatile("dsb" ::: "memory");     /* in RAM before the reset (see bb_crumb_c) */

        /* ~8 ms without refresh: the MCU must reset and come back above */
        CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
        DWT->CYCCNT = 0U;
        DWT->CTRL  |= DWT_CTRL_CYCCNTENA_Msk;
        wdog_enable(WDTEST_TIMEOUT_MS, false, false);

        while(DWT->CYCCNT < ((SystemCoreClock / 1000U) * WDTEST_WAIT_MS))
        {
        }

        /* Still here: the watchdog did not reset the MCU */
        wdog_disable();
        nv.wdtest       = WDTEST_DONE;
        nv.wdog_tested  = 1U;
        nv.wdog_test_ok = 0U;
    } else
    {
        /* warm reset: nothing to test */
    }

    /* ---- Explain this reset with what the previous boot left ---- */
    info.abnormal = false;

    if(!back_from_test && ((srs0 & RCM_SRS0_WDOG_MASK) != 0U))
    {
        nv.wdog_resets++;
        info.abnormal = true;
    }
    if((srs1 & RCM_SRS1_LOCKUP_MASK) != 0U)
    {
        info.abnormal = true;           /* a fault inside the fault handler */
    }
    if((nv.fault.magic == BB_RECORD_MAGIC) && (nv.fault.boot + 1U == nv.boot))
    {
        if(nv.fault.type == (uint8_t)BB_TASK_HUNG)
        {
            nv.hung_resets++;
        } else
        {
            nv.fault_resets++;
        }
        info.abnormal = true;
    }

    info.srs0         = srs0;
    info.srs1         = srs1;
    info.cold_srs0    = nv.cold_srs0;
    info.cold_srs1    = nv.cold_srs1;
    info.boot         = nv.boot;
    info.wdog_resets  = nv.wdog_resets;
    info.fault_resets = nv.fault_resets;
    info.hung_resets  = nv.hung_resets;
    info.wdog_tested  = (nv.wdog_tested != 0U);
    info.wdog_test_ok = (nv.wdog_test_ok != 0U);
    info.fault = (nv.fault.magic == BB_RECORD_MAGIC) ? &nv.fault : (const bb_record_t *)0;
    info.crumb = ((nv.crumb.magic == BB_RECORD_MAGIC) && (nv.crumb.boot + 1U == nv.boot)) ?
                 &nv.crumb : (const bb_record_t *)0;

    /* Is the record area really outside .bss? (if not, it is zeroed on every
     * reset and the black box always looks empty) */
    if((_noinit != (char *)0) && (_end_noinit != (char *)0))
    {
        uint32_t a = (uint32_t)&nv;
        info.noinit_ok = (a >= (uint32_t)_noinit) && ((a + sizeof(nv)) <= (uint32_t)_end_noinit);
    } else
    {
        info.noinit_ok = true;          /* no symbols: cannot tell */
    }
}

const bb_info_t *bb_info(void)
{
    return &info;
}

bool bb_was_manual(void)
{
    return (nv.manual_boot != 0U) && (nv.manual_boot + 1U == nv.boot);
}

void bb_enable_fault_handlers(void)
{
    SCB->SHCSR |= SCB_SHCSR_MEMFAULTENA_Msk | SCB_SHCSR_BUSFAULTENA_Msk | SCB_SHCSR_USGFAULTENA_Msk;
}

void bb_task_hung(OS_TCB *tcb, uint8_t task_id, uint32_t age_ms)
{
    bb_record_t *r = &nv.fault;
    CPU_SR_ALLOC();

    CPU_CRITICAL_ENTER();
    memset(r, 0, sizeof(*r));
    r->boot    = nv.boot;
    r->type    = (uint8_t)BB_TASK_HUNG;
    r->task_id = task_id;
    r->age_ms  = age_ms;
    r->tick    = (uint32_t)OSTickCtr;
    if(tcb != (OS_TCB *)0)
    {
        r->task_prio  = (uint8_t)tcb->Prio;
        r->pend_on    = (uint8_t)tcb->PendOn;
        r->task_state = (uint8_t)tcb->TaskState;
#if OS_CFG_DBG_EN > 0u
        copy_name(r->task, (const char *)tcb->NamePtr, sizeof(r->task));
        if(tcb->PendOn != OS_TASK_PEND_ON_NOTHING)
        {
            copy_name(r->object, (const char *)tcb->DbgNamePtr, sizeof(r->object));
        }
#endif
    }
    r->magic = BB_RECORD_MAGIC;
    CPU_CRITICAL_EXIT();
}

void bb_reset(void)
{
    nv.manual_boot = nv.boot;
    reset_now();
}

void bb_clear(void)
{
    CPU_SR_ALLOC();

    CPU_CRITICAL_ENTER();
    nv.fault.magic = 0U;
    nv.crumb.magic = 0U;
    info.fault = (const bb_record_t *)0;
    info.crumb = (const bb_record_t *)0;
    CPU_CRITICAL_EXIT();
}

const char *bb_type_name(uint8_t type)
{
    switch(type)
    {
        case BB_HARDFAULT:  return "HardFault";
        case BB_MEMMANAGE:  return "MemManage";
        case BB_BUSFAULT:   return "BusFault";
        case BB_USAGEFAULT: return "UsageFault";
        case BB_WDOG_IRQ:   return "Watchdog";
        case BB_TASK_HUNG:  return "Tarea colgada";
        case BB_NMI:        return "NMI";
        case BB_MANUAL:     return "Reinicio pedido";
        default:            return "?";
    }
}

/*******************************************************************************
 * FAULT HANDLERS
 * The naked part finds the stack the core used to save the frame (EXC_RETURN
 * bit 2: 0 = MSP, 1 = PSP) and jumps to C with: r0 = frame, r1 = EXC_RETURN,
 * r2 = record type.
 ******************************************************************************/

__attribute__((naked)) void HardFault_Handler(void)
{
    __asm volatile(
        "  tst   lr, #4          \n"
        "  ite   eq              \n"
        "  mrseq r0, msp         \n"
        "  mrsne r0, psp         \n"
        "  mov   r1, lr          \n"
        "  movs  r2, #1          \n"    /* BB_HARDFAULT */
        "  b     bb_fault_c      \n");
}

__attribute__((naked)) void MemManage_Handler(void)
{
    __asm volatile(
        "  tst   lr, #4          \n"
        "  ite   eq              \n"
        "  mrseq r0, msp         \n"
        "  mrsne r0, psp         \n"
        "  mov   r1, lr          \n"
        "  movs  r2, #2          \n"    /* BB_MEMMANAGE */
        "  b     bb_fault_c      \n");
}

__attribute__((naked)) void BusFault_Handler(void)
{
    __asm volatile(
        "  tst   lr, #4          \n"
        "  ite   eq              \n"
        "  mrseq r0, msp         \n"
        "  mrsne r0, psp         \n"
        "  mov   r1, lr          \n"
        "  movs  r2, #3          \n"    /* BB_BUSFAULT */
        "  b     bb_fault_c      \n");
}

__attribute__((naked)) void UsageFault_Handler(void)
{
    __asm volatile(
        "  tst   lr, #4          \n"
        "  ite   eq              \n"
        "  mrseq r0, msp         \n"
        "  mrsne r0, psp         \n"
        "  mov   r1, lr          \n"
        "  movs  r2, #4          \n"    /* BB_USAGEFAULT */
        "  b     bb_fault_c      \n");
}

/**
 * @brief Watchdog breadcrumb: the reset comes ~256 bus clocks (~500 CPU
 *        cycles) after this interrupt, so the C part is short.
 */
__attribute__((naked)) void WDOG_EWM_IRQHandler(void)
{
    __asm volatile(
        "  tst   lr, #4          \n"
        "  ite   eq              \n"
        "  mrseq r0, msp         \n"
        "  mrsne r0, psp         \n"
        "  mov   r1, lr          \n"
        "  b     bb_crumb_c      \n");
}

/**
 * @brief NMI (PTA4 = SW3 before the firmware makes it a GPIO): counted, ignored.
 */
void NMI_Handler(void)
{
    nv.nmi_count++;
}

void bb_fault_c(uint32_t *frame, uint32_t exc_return, uint32_t type)
{
    bb_record_t *r    = &nv.fault;
    uint32_t     cfsr = SCB->CFSR;
    uint32_t     sp   = (uint32_t)frame;

    r->magic      = 0U;                 /* invalid while being written */
    r->boot       = nv.boot;
    r->type       = (uint8_t)type;
    r->exc_return = exc_return;
    r->cfsr       = cfsr;
    r->hfsr       = SCB->HFSR;
    r->mmfar      = SCB->MMFAR;
    r->bfar       = SCB->BFAR;
    r->tick       = (uint32_t)OSTickCtr;
    r->age_ms     = 0U;
    r->frame_ok   = ((cfsr & CFSR_STACK_ERRORS) == 0U) && in_ram(sp, 32U);
    r->exc        = 0U;

    if(r->frame_ok)
    {
        /* Size of the frame: 8 words, or 26 with the FPU registers (EXC_RETURN
         * bit 4 = 0); xPSR bit 9: one more word of alignment */
        uint32_t above = sp + (((exc_return & 0x10U) != 0U) ? 32U : 104U);

        for(uint32_t i = 0; i < 8U; i++)
        {
            r->r[i] = frame[i];
        }
        if((r->r[7] & (1UL << 9)) != 0U)
        {
            above += 4U;
        }
        r->sp  = above;
        r->exc = (uint8_t)(r->r[7] & 0xFFU);
        for(uint32_t i = 0; i < 8U; i++)
        {
            r->stack[i] = in_ram(above + 4U * i, 4U) ? *(const uint32_t *)(above + 4U * i) : 0U;
        }
    } else
    {
        r->sp = sp;
        memset(r->r, 0, sizeof(r->r));
        memset(r->stack, 0, sizeof(r->stack));
    }

    current_task(r);
    r->magic = BB_RECORD_MAGIC;

    /* A debugger is connected: stop here to look at it */
    if((CoreDebug->DHCSR & CoreDebug_DHCSR_C_DEBUGEN_Msk) != 0U)
    {
        __BKPT(0);
    }

    reset_now();
}

void bb_crumb_c(uint32_t *frame, uint32_t exc_return)
{
    bb_record_t *r  = &nv.crumb;
    uint32_t     sp = (uint32_t)frame;

    r->magic      = 0U;
    r->boot       = nv.boot;
    r->type       = (uint8_t)BB_WDOG_IRQ;
    r->exc_return = exc_return;
    r->tick       = (uint32_t)OSTickCtr;
    r->frame_ok   = in_ram(sp, 32U);
    if(r->frame_ok)
    {
        r->r[5] = frame[5];             /* LR */
        r->r[6] = frame[6];             /* PC: where the CPU was looping */
        r->r[7] = frame[7];             /* xPSR: IPSR != 0 -> it was inside an ISR */
        r->exc  = (uint8_t)(frame[7] & 0xFFU);
    }
    r->sp = sp;
    current_task(r);
    r->magic = BB_RECORD_MAGIC;

    /* The loop below never ends and nothing reads `nv` afterwards: without
     * this barrier GCC -O2 removes the last stores as dead (it did: the
     * record never got its magic). "memory" forces them, DSB completes them. */
    __asm volatile("dsb" ::: "memory");

    while(1)
    {
        /* the watchdog resets the MCU in a few microseconds */
    }
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

static bool in_ram(uint32_t address, uint32_t length)
{
    return (address >= RAM_START) && (address <= RAM_END) && (length <= (RAM_END - address)) &&
           ((address & 3U) == 0U);
}

static void copy_name(char *dst, const char *src, uint32_t size)
{
    uint32_t i = 0U;

    if((src != (const char *)0) && ((uint32_t)src < RAM_END))
    {
        for(; (i + 1U < size) && (src[i] != '\0'); i++)
        {
            dst[i] = src[i];
        }
    }
    dst[i] = '\0';
}

/**
 * @brief Name, priority and trace id of the task that was running.
 */
static void current_task(bb_record_t *r)
{
    const OS_TCB *tcb = OSTCBCurPtr;

    if((OSRunning == OS_STATE_OS_RUNNING) && in_ram((uint32_t)tcb, sizeof(OS_TCB)))
    {
        r->task_prio = (uint8_t)tcb->Prio;
        r->task_id   = (uint8_t)tcb->RegTbl[0];
#if OS_CFG_DBG_EN > 0u
        copy_name(r->task, (const char *)tcb->NamePtr, sizeof(r->task));
#else
        r->task[0] = '\0';
#endif
    } else
    {
        r->task_prio = 0xFFU;
        r->task_id   = 0U;
        copy_name(r->task, "main", sizeof(r->task));
    }
}

static void reset_now(void)
{
    NVIC_SystemReset();     /* SYSRESETREQ: RCM_SRS1.SW at the next start-up */
    while(1)
    {
        /* the reset takes a few cycles */
    }
}
