/***************************************************************************//**
  @file     serial_out.c
  @brief    Two 74HC595 shift registers in series (display board)
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "serial_out.h"
#include "gpio.h"
#include "board.h"
#include "hardware.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define FRAME_BITS      14U     /**< sel(2) + status(2) + seg(8) + padding(2) */

/* Direct register access (this runs in the display ISR) */
#define PIN_GPIO(pin)   ((GPIO_Type *)(GPIOA_BASE + 0x40UL * (uint32_t)PIN2PORT(pin)))
#define PIN_MASK(pin)   (1UL << PIN2NUM(pin))
#define PIN_SET(pin)    (PIN_GPIO(pin)->PSOR = PIN_MASK(pin))
#define PIN_CLR(pin)    (PIN_GPIO(pin)->PCOR = PIN_MASK(pin))

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

/**
 * @brief Busy-waits a few CPU cycles (sub-microsecond setup/hold times).
 */
static inline void half_period_delay(void);

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

bool serial_out_INIT(void)
{
    gpioMode(PIN_SERIAL, OUTPUT);
    gpioMode(PIN_SCLK, OUTPUT);
    gpioMode(PIN_RCLK, OUTPUT);
    gpioMode(PIN_OE, OUTPUT);

    gpioWrite(PIN_SERIAL, LOW);
    gpioWrite(PIN_SCLK, LOW);
    gpioWrite(PIN_RCLK, LOW);
    gpioWrite(PIN_OE, LOW);     /* outputs enabled (active low) */

    /* Cycle counter used for the short delays (also enabled by CPU_Init) */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL        |= DWT_CTRL_CYCCNTENA_Msk;

    return true;
}

void serial_out(uint8_t seg, uint8_t sel, uint8_t status)
{
    for(uint8_t i = 0; i < FRAME_BITS; i++)
    {
        bool data;

        if(i < 2U)
        {
            /* Bits 0-1: digit selection, MSB first */
            data = (sel & 0x02U) != 0U;
            sel <<= 1;
        } else if(i < 4U)
        {
            /* Bits 2-3: status LED code, MSB first */
            data = (status & 0x02U) != 0U;
            status <<= 1;
        } else if((i != 5U) && (i != 13U))
        {
            /* Bits 4, 6-12: segments a..dp, LSB first */
            data = (seg & 0x01U) != 0U;
            seg >>= 1;
        } else
        {
            /* Bits 5 and 13: padding required by the board routing */
            data = false;
        }

        /* Data is presented while SCLK is low and shifted on the rising edge */
        PIN_CLR(PIN_SCLK);
        if(data)
        {
            PIN_SET(PIN_SERIAL);
        } else
        {
            PIN_CLR(PIN_SERIAL);
        }
        half_period_delay();
        PIN_SET(PIN_SCLK);
        half_period_delay();
    }
    PIN_CLR(PIN_SCLK);

    /* Latch: outputs disabled while the storage register is updated (avoids ghosting) */
    PIN_SET(PIN_OE);
    PIN_SET(PIN_RCLK);
    half_period_delay();
    PIN_CLR(PIN_OE);
    PIN_CLR(PIN_RCLK);
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

static inline void half_period_delay(void)
{
    uint32_t start = DWT->CYCCNT;

    while((DWT->CYCCNT - start) < SERIAL_OUT_HALF_PERIOD_CYCLES)
    {
        /* sub-microsecond hardware delay: setup/hold time of the 74HC595 */
    }
}
