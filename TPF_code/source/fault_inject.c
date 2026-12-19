/***************************************************************************//**
  @file     fault_inject.c
  @brief    Faults on purpose, to show the watchdog and the black box (iteration 6)
 ******************************************************************************/

#include "fault_inject.h"
#include "hardware.h"
#include <os.h>
#include <string.h>

#define IRQ_PRIO_FAULT_ISR  5U          /**< Below the card reader, display and encoder: they keep working */

static const char * const names[FAULT_COUNT] = {
    "", "colgar", "bloquear", "isr", "bus", "div0", "nulo", "udf"
};

void SWI_IRQHandler(void);

fault_kind_t fault_parse(const char *name)
{
    for(uint8_t k = 1U; k < (uint8_t)FAULT_COUNT; k++)
    {
        if(strcmp(name, names[k]) == 0)
        {
            return (fault_kind_t)k;
        }
    }
    return FAULT_NONE;
}

const char *fault_name(fault_kind_t kind)
{
    return (kind < FAULT_COUNT) ? names[kind] : "?";
}

void fault_now(fault_kind_t kind)
{
    switch(kind)
    {
        case FAULT_ISR:
            NVIC_SetPriority(SWI_IRQn, IRQ_PRIO_FAULT_ISR);
            NVIC_EnableIRQ(SWI_IRQn);
            NVIC_SetPendingIRQ(SWI_IRQn);       /* software-triggered interrupt */
            break;

        case FAULT_BUS:
            /* ADC1 with its clock gate off (SIM_SCGC3.ADC1 = 0): bus error */
            SIM->SCGC3 &= ~SIM_SCGC3_ADC1_MASK;
            (void)*(volatile uint32_t *)ADC1_BASE;
            break;

        case FAULT_DIV0:
        {
            volatile int32_t a = 1;
            volatile int32_t b = 0;
            volatile int32_t c;

            SCB->CCR |= SCB_CCR_DIV_0_TRP_Msk;  /* without it, x / 0 = 0 on the Cortex-M */
            c = a / b;
            (void)c;
            break;
        }

        case FAULT_NULL:
        {
            void (* volatile f)(void) = (void (*)(void))0;
            f();
            break;
        }

        case FAULT_UDF:
            __asm volatile("udf #0");
            break;

        default:
            break;
    }
}

__attribute__((noinline)) void fault_spin_forever(void)
{
    volatile uint32_t loops = 0U;

    while(1)
    {
        loops++;            /* never blocks, never checks in */
    }
}

void fault_block_forever(void)
{
    static OS_SEM never;
    OS_ERR err;

    OSSemCreate(&never, (CPU_CHAR *)"Sem falla", (OS_SEM_CTR)0, &err);
    (void)OSSemPend(&never, (OS_TICK)0, OS_OPT_PEND_BLOCKING, (CPU_TS *)0, &err);
}

/**
 * @brief The ISR that never returns (FAULT_ISR).
 */
void SWI_IRQHandler(void)
{
    while(1)
    {
    }
}
