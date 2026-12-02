/***************************************************************************//**
  @file     card_reader.c
  @brief    Magnetic stripe card reader driver (RTOS)
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "gpio.h"
#include "card_reader.h"
#include "card_decoder.h"
#include "board.h"
#include <string.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define BUFFER_MAX_BITS 250U                /**< Maximum capacity of the bit buffer */

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static void enable_IRQHandler(void);
static void clock_IRQHandler(void);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

static OS_SEM cardSem;                                       /**< "swipe captured" */

static volatile uint8_t  dataBuffer[BUFFER_MAX_BITS];        /**< One bit per byte, as in TP1 */
static volatile uint16_t bitCount;                           /**< Bits captured in this swipe */
static volatile bool     reading;                            /**< Swipe in progress */
static volatile bool     captured;                           /**< Buffer owned by the task */

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

bool card_reader_INIT(void)
{
    OS_ERR err;

    OSSemCreate(&cardSem, "Card swipe", (OS_SEM_CTR)0, &err);
    if(err != OS_ERR_NONE)
    {
        return false;
    }

    gpioMode(PIN_CR_ENABLE, INPUT);
    gpioMode(PIN_CR_CLOCK, INPUT);
    gpioMode(PIN_CR_DATA, INPUT);

    bitCount = 0U;
    reading  = false;
    captured = false;

    gpioIRQPriority(PIN_CR_ENABLE, IRQ_PRIO_CARD_READER);   /* PORTD */

    bool enable_flag = gpioIRQ(PIN_CR_ENABLE, GPIO_IRQ_MODE_BOTH_EDGES, enable_IRQHandler);
    bool clock_flag  = gpioIRQ(PIN_CR_CLOCK, GPIO_IRQ_MODE_FALLING_EDGE, clock_IRQHandler);

    return enable_flag && clock_flag;
}

OS_SEM *card_reader_Semaphore(void)
{
    return &cardSem;
}

bool card_reader_Read(track2_card_t *card)
{
    bool ok = false;

    if(card == (track2_card_t *)0)
    {
        card_reader_Discard();
        return false;
    }

    /* The decoder appends to pan[] and additional_data[]: start from an empty
     * card on every swipe (TP1 reused a static card without clearing it, so
     * the second swipe overflowed the PAN and was rejected). */
    memset(card, 0, sizeof(*card));

    if(captured)
    {
        ok = card_decode_track2(dataBuffer, bitCount, card);
        captured = false;           /* buffer back to the ISR (single byte write) */
    }

    return ok;
}

void card_reader_Discard(void)
{
    captured = false;
}

bool card_reader_Wait(OS_TICK timeout_ticks)
{
    OS_ERR err;

    (void)OSSemPend(&cardSem, timeout_ticks, OS_OPT_PEND_BLOCKING, (CPU_TS *)0, &err);

    return (err == OS_ERR_NONE);
}

/*******************************************************************************
 * INTERRUPT SERVICE ROUTINES & LOCAL FUNCTIONS
 ******************************************************************************/

/**
 * @brief ENABLE edges (active low): falling = swipe starts, rising = swipe ends.
 */
static void enable_IRQHandler(void)
{
    if(gpioRead(PIN_CR_ENABLE))
    {
        if(reading)
        {
            OS_ERR err;

            reading  = false;
            captured = true;        /* from now on the task owns the buffer */
            OSSemPost(&cardSem, OS_OPT_POST_1, &err);
        }
    } else
    {
        if(!captured)               /* previous swipe not consumed yet: ignore this one */
        {
            bitCount = 0U;
            reading  = true;
        }
    }
}

/**
 * @brief CLOCK falling edge: DATA is stable, store it (active low).
 */
static void clock_IRQHandler(void)
{
    if(reading && (bitCount < BUFFER_MAX_BITS))
    {
        dataBuffer[bitCount] = gpioRead(PIN_CR_DATA) ? (uint8_t)0U : (uint8_t)1U;
        bitCount++;
    }
}
