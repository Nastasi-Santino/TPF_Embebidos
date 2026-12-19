/***************************************************************************//**
  @file     buttons.c
  @brief    SW2 and SW3 of the FRDM-K64F (iteration 6)
 ******************************************************************************/

#include "buttons.h"
#include "board.h"
#include "App.h"
#include "hardware.h"
#include <os.h>

#define DEBOUNCE_MS     250U

static void sw2_isr(void);
static void sw3_isr(void);
static bool accept(OS_TICK *last);

static OS_TICK last_sw2;
static OS_TICK last_sw3;

void buttons_early_init(void)
{
    gpioMode(PIN_SW3, SW_INPUT_TYPE);       /* PTA4: GPIO instead of NMI_b */
}

bool buttons_INIT(void)
{
    bool ok;

    gpioMode(PIN_SW2, SW_INPUT_TYPE);
    gpioMode(PIN_SW3, SW_INPUT_TYPE);

    /* PORTC is shared with the encoder (same level, see board.h); PORTA alone */
    gpioIRQPriority(PIN_SW2, IRQ_PRIO_INPUT);
    gpioIRQPriority(PIN_SW3, IRQ_PRIO_INPUT);

    ok = gpioIRQ(PIN_SW2, GPIO_IRQ_MODE_FALLING_EDGE, sw2_isr);
    ok = gpioIRQ(PIN_SW3, GPIO_IRQ_MODE_FALLING_EDGE, sw3_isr) && ok;

    return ok;
}

/**
 * @brief First edge of a press: accepted; edges in the next 250 ms: bounces.
 */
static bool accept(OS_TICK *last)
{
    OS_ERR  err;
    OS_TICK now = OSTimeGet(&err);
    OS_TICK lockout = (OS_TICK)((DEBOUNCE_MS * (uint32_t)OSCfg_TickRate_Hz) / 1000U);

    if((OS_TICK)(now - *last) < lockout)
    {
        return false;
    }
    *last = now;
    return true;
}

static void sw2_isr(void)
{
    if(accept(&last_sw2))
    {
        (void)App_Request(APP_REQ_DEMO);
    }
}

static void sw3_isr(void)
{
    if(accept(&last_sw3))
    {
        (void)App_Request(APP_REQ_REST);
    }
}
