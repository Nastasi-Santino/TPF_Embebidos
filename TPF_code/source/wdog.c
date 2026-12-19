/***************************************************************************//**
  @file     wdog.c
  @brief    K64 watchdog (WDOG) driver (iteration 6)
 ******************************************************************************/

#include "wdog.h"
#include "hardware.h"
#include "board.h"

#define WDOG_UNLOCK_KEY1    0xC520U
#define WDOG_UNLOCK_KEY2    0xD928U
#define WDOG_REFRESH_KEY1   0xA602U
#define WDOG_REFRESH_KEY2   0xB480U

/* STCTRLH bit 8 is reserved and reads as 1 (the start-up code writes it too) */
#define WDOG_STCTRLH_RESERVED   0x0100U

static void unlock(void)
{
    WDOG->UNLOCK = WDOG_UNLOCK_KEY1;
    WDOG->UNLOCK = WDOG_UNLOCK_KEY2;
    __NOP();                            /* one bus clock before the first write */
    __NOP();
}

void wdog_enable(uint32_t timeout_ms, bool breadcrumb, bool lock)
{
    uint16_t ctrl = (uint16_t)(WDOG_STCTRLH_WDOGEN_MASK |     /* on */
                               WDOG_STCTRLH_WAITEN_MASK |     /* keeps counting during WFI */
                               WDOG_STCTRLH_STOPEN_MASK |
                               WDOG_STCTRLH_RESERVED);         /* CLKSRC = 0: LPO; DBGEN = 0 */

    if(timeout_ms < 4U)
    {
        timeout_ms = 4U;                /* minimum time-out of the WDOG */
    }
    if(breadcrumb)
    {
        ctrl |= WDOG_STCTRLH_IRQRSTEN_MASK;
        NVIC_SetPriority(WDOG_EWM_IRQn, IRQ_PRIO_WATCHDOG);
        NVIC_ClearPendingIRQ(WDOG_EWM_IRQn);
        NVIC_EnableIRQ(WDOG_EWM_IRQn);
    }
    if(!lock)
    {
        ctrl |= WDOG_STCTRLH_ALLOWUPDATE_MASK;
    }

    __disable_irq();
    unlock();
    WDOG->TOVALH  = (uint16_t)(timeout_ms >> 16);
    WDOG->TOVALL  = (uint16_t)(timeout_ms & 0xFFFFU);
    WDOG->WINH    = 0U;                 /* no window: refresh any time */
    WDOG->WINL    = 0U;
    WDOG->PRESC   = 0U;                 /* LPO / 1 = 1 kHz */
    WDOG->STCTRLH = ctrl;               /* last: enables it */
    __enable_irq();
}

void wdog_disable(void)
{
    __disable_irq();
    unlock();
    WDOG->STCTRLH = (uint16_t)(WDOG_STCTRLH_ALLOWUPDATE_MASK | WDOG_STCTRLH_RESERVED);
    __enable_irq();
}

void wdog_refresh(void)
{
    uint32_t primask = __get_PRIMASK();

    __disable_irq();
    WDOG->REFRESH = WDOG_REFRESH_KEY1;
    WDOG->REFRESH = WDOG_REFRESH_KEY2;
    __set_PRIMASK(primask);
}

bool wdog_enabled(void)
{
    return (WDOG->STCTRLH & WDOG_STCTRLH_WDOGEN_MASK) != 0U;
}

uint16_t wdog_reset_count(void)
{
    return WDOG->RSTCNT;
}

void wdog_clear_reset_count(void)
{
    WDOG->RSTCNT = 0xFFFFU;             /* write 1 to clear */
}
