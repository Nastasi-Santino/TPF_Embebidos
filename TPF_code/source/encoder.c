/***************************************************************************//**
  @file     encoder.c
  @brief    Rotary encoder and push-button driver (RTOS)
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "encoder.h"
#include "gpio.h"
#include "pit.h"
#include "board.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define SAMPLER_PERIOD_US   1000U   /**< Validation windows are counted in 1 ms steps */

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static void A_IRQHandler(void);
static void B_IRQHandler(void);
static void SW_IRQHandler(void);
static void sampler_ISR(void);
static void sampler_start(void);
static void post_event(encoder_event_t ev);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

static OS_Q encoderQ;                   /**< Driver -> application events */

/* Shared only by ISRs of the SAME NVIC priority (PORTB, PORTC, PIT1):
 * they never preempt each other, so no critical section is needed. */
static uint8_t a_window;                /**< ms left in the A validation window (0 = idle) */
static uint8_t b_window;                /**< ms left in the B validation window (0 = idle) */
static uint8_t sw_window;               /**< ms the button level must stay stable (0 = idle) */
static bool    a_active;                /**< A validated low */
static bool    b_active;                /**< B validated low */

static volatile bool     sw_pressed;    /**< Debounced button state */
static volatile uint32_t lost_events;   /**< Queue full counter */

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

bool encoder_INIT(void)
{
    OS_ERR err;

    OSQCreate(&encoderQ, "Encoder events", (OS_MSG_QTY)ENCODER_QUEUE_SIZE, &err);
    if(err != OS_ERR_NONE)
    {
        return false;
    }

    /* The board has 10k pull-ups on A, B and the switch (all active low) */
    gpioMode(PIN_SW_ENCODER, INPUT);
    gpioMode(PIN_A_ENCODER, INPUT);
    gpioMode(PIN_B_ENCODER, INPUT);

    sw_pressed = !gpioRead(PIN_SW_ENCODER);

    const pit_config_t cfg = {
        .period_us = SAMPLER_PERIOD_US,
        .callback  = sampler_ISR,
        .irq_prio  = IRQ_PRIO_INPUT,
        .os_aware  = true               /* it posts to encoderQ */
    };
    if(!pitInit(PIT_CH_INPUT, &cfg))    /* left stopped until an edge arrives */
    {
        return false;
    }

    gpioIRQPriority(PIN_A_ENCODER, IRQ_PRIO_INPUT);     /* PORTB */
    gpioIRQPriority(PIN_B_ENCODER, IRQ_PRIO_INPUT);     /* PORTC (also the switch) */

    bool ok = gpioIRQ(PIN_A_ENCODER, GPIO_IRQ_MODE_FALLING_EDGE, A_IRQHandler);
    ok = gpioIRQ(PIN_B_ENCODER, GPIO_IRQ_MODE_FALLING_EDGE, B_IRQHandler) && ok;
    ok = gpioIRQ(PIN_SW_ENCODER, GPIO_IRQ_MODE_BOTH_EDGES, SW_IRQHandler) && ok;

    return ok;
}

OS_Q *encoder_EventQueue(void)
{
    return &encoderQ;
}

encoder_event_t encoder_WaitEvent(OS_TICK timeout_ticks)
{
    OS_ERR      err;
    OS_MSG_SIZE size;
    void       *msg;

    msg = OSQPend(&encoderQ, timeout_ticks, OS_OPT_PEND_BLOCKING, &size, (CPU_TS *)0, &err);

    return (err == OS_ERR_NONE) ? encoder_EventFromMsg(msg) : ENC_EV_NONE;
}

bool encoder_ButtonIsPressed(void)
{
    return sw_pressed;
}

uint32_t encoder_LostEvents(void)
{
    return lost_events;
}

/*******************************************************************************
 * INTERRUPT SERVICE ROUTINES & LOCAL FUNCTIONS
 ******************************************************************************/

/**
 * @brief Falling edge on A: opens the validation window (later edges of the
 *        same bounce burst are ignored, as in TP1).
 */
static void A_IRQHandler(void)
{
    if(a_window == 0U)
    {
        a_window = ENCODER_VALIDATION_MS;
        sampler_start();
    }
}

/**
 * @brief Falling edge on B: opens the validation window.
 */
static void B_IRQHandler(void)
{
    if(b_window == 0U)
    {
        b_window = ENCODER_VALIDATION_MS;
        sampler_start();
    }
}

/**
 * @brief Any edge on the switch restarts the debounce window: the level is
 *        accepted once it has been stable for BUTTON_DEBOUNCE_MS.
 */
static void SW_IRQHandler(void)
{
    sw_window = BUTTON_DEBOUNCE_MS;
    sampler_start();
}

/**
 * @brief 1 ms tick (PIT1), only while a window is open.
 * @details Direction rule of TP1: if A is validated low while B is already
 *          validated low, the rotation is clockwise; if B is validated last,
 *          it is counter-clockwise.
 */
static void sampler_ISR(void)
{
    if((a_window != 0U) && (--a_window == 0U))
    {
        if(!gpioRead(PIN_A_ENCODER))
        {
            a_active = true;
            if(b_active)
            {
                post_event(ENC_EV_RIGHT);
                a_active = false;
                b_active = false;
            }
        } else
        {
            a_active = false;       /* it was a glitch */
        }
    }

    if((b_window != 0U) && (--b_window == 0U))
    {
        if(!gpioRead(PIN_B_ENCODER))
        {
            b_active = true;
            if(a_active)
            {
                post_event(ENC_EV_LEFT);
                a_active = false;
                b_active = false;
            }
        } else
        {
            b_active = false;
        }
    }

    if((sw_window != 0U) && (--sw_window == 0U))
    {
        bool pressed = !gpioRead(PIN_SW_ENCODER);

        if(pressed != sw_pressed)
        {
            sw_pressed = pressed;
            if(pressed)
            {
                post_event(ENC_EV_PRESS);
            }
        }
    }

    /* Nothing left to validate: no more periodic interrupts until the next edge */
    if((a_window == 0U) && (b_window == 0U) && (sw_window == 0U))
    {
        pitStop(PIT_CH_INPUT);
    }
}

static void sampler_start(void)
{
    if(!pitIsRunning(PIT_CH_INPUT))
    {
        pitStart(PIT_CH_INPUT);
    }
}

/**
 * @brief Posts an event from interrupt context. Never blocks.
 */
static void post_event(encoder_event_t ev)
{
    OS_ERR err;

    OSQPost(&encoderQ, (void *)(uintptr_t)ev, (OS_MSG_SIZE)0u, OS_OPT_POST_FIFO, &err);
    if(err != OS_ERR_NONE)
    {
        lost_events++;
    }
}
