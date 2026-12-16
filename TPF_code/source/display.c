/***************************************************************************//**
  @file     display.c
  @brief    4-digit 7-segment display and status LEDs (display board)
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "display.h"
#include "serial_out.h"
#include "pit.h"
#include "board.h"
#include <cpu.h>              /* CPU_CRITICAL_ENTER / EXIT (uC/CPU) */

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

/** Time slot of each digit: 4 digits x 2.5 ms = 10 ms -> 100 Hz refresh */
#define DIGIT_PERIOD_US     (1000000U / (REFRESH_RATE_HZ * DISPLAY_COUNT))

/** Number of brightness steps (the slot is divided in 10 parts, as in TP1) */
#define BRIGHTNESS_STEPS    10U

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

/**
 * @brief PIT0 callback (short ISR, no OS calls): multiplexing and brightness PWM.
 */
static void refresh_isr(void);

/**
 * @brief Converts a character code to a 7-segment bitmask.
 */
static uint8_t numberToSegments(uint8_t num, bool decimalPoint);

/**
 * @brief Status LED to light during the next digit slot (same rules as TP1).
 */
static uint8_t next_led(uint8_t status, uint8_t column, uint8_t current);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

/* Shared Thread -> ISR. Written only inside a critical section. */
static volatile uint8_t frame_seg[DISPLAY_COUNT];   /**< Segments of each digit */
static volatile uint8_t frame_status;               /**< Status LED combination */
static volatile uint8_t duty = HUNDRED_PERCENT_BRIGTHNESS;  /**< Brightness, 1..10 (atomic byte) */

/* Private to the ISR */
static uint8_t  isr_column;         /**< Digit being shown */
static uint8_t  isr_led;            /**< Status LED being shown */
static bool     isr_blank_pending;  /**< true: the next event turns the segments off */
static uint32_t isr_off_time;       /**< Off-time of the current slot (us) */

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

bool display_INIT(void)
{
    if(!serial_out_INIT())
    {
        return false;
    }

    for(uint8_t i = 0; i < DISPLAY_COUNT; i++)
    {
        frame_seg[i] = 0x00U;
    }
    frame_status = ALL_LEDS_OFF;

    const pit_config_t cfg = {
        .period_us = DIGIT_PERIOD_US,
        .callback  = refresh_isr,
        .irq_prio  = IRQ_PRIO_DISPLAY,
        .os_aware  = false              /* short ISR: never calls the OS */
    };

    if(!pitInit(PIT_CH_DISPLAY, &cfg))
    {
        return false;
    }
    pitStart(PIT_CH_DISPLAY);

    return true;
}

void display_setBrightness(uint8_t brightness)
{
    if(brightness < TEN_PERCENT_BRIGTHNESS)
    {
        brightness = TEN_PERCENT_BRIGTHNESS;
    } else if(brightness > HUNDRED_PERCENT_BRIGTHNESS)
    {
        brightness = HUNDRED_PERCENT_BRIGTHNESS;
    }

    duty = brightness;      /* single byte: atomic for the ISR */
}

uint8_t display_getBrightness(void)
{
    return duty;
}

void display_print(const uint8_t *data, uint8_t data_length,
                   uint8_t selection, uint8_t mode, bool hidden, uint8_t row, uint8_t status)
{
    uint8_t seg[DISPLAY_COUNT];

    if(data == (const uint8_t *)0)
    {
        data_length = 0U;
    }

    for(uint8_t column = 0; column < DISPLAY_COUNT; column++)
    {
        uint8_t index;

        if(mode == EDITING)
        {
            /* Last entered characters plus the selection (with decimal point) in
             * the first free column. With 3 or more characters the selection is
             * always in the last column. */
            uint8_t selection_column;

            if(data_length >= DISPLAY_COUNT - 1U)
            {
                selection_column = DISPLAY_COUNT - 1U;
                index = (uint8_t)(data_length - (DISPLAY_COUNT - 1U) + column);
            } else
            {
                selection_column = data_length;
                index = column;
            }

            if(column == selection_column)
            {
                seg[column] = numberToSegments(selection, true);
            } else if(index < data_length)
            {
                seg[column] = hidden ? numberToSegments(CH_DASH, false)
                                     : numberToSegments(data[index], false);
            } else
            {
                seg[column] = 0x00U;
            }
        } else
        {
            /* COMPLETE: 4 characters per row. Bit 7 of a code lights the decimal point. */
            index = (uint8_t)(column + row * DISPLAY_COUNT);

            if(index < data_length)
            {
                seg[column] = numberToSegments(data[index] & (uint8_t)~CH_DP,
                                               (data[index] & CH_DP) != 0U);
            } else
            {
                seg[column] = 0x00U;
            }
        }
    }

    /* Publish the whole frame atomically to the refresh ISR */
    CPU_SR_ALLOC();
    CPU_CRITICAL_ENTER();
    for(uint8_t i = 0; i < DISPLAY_COUNT; i++)
    {
        frame_seg[i] = seg[i];
    }
    frame_status = status;
    CPU_CRITICAL_EXIT();
}

/*******************************************************************************
 * INTERRUPT SERVICE ROUTINES & LOCAL FUNCTIONS
 ******************************************************************************/

/**
 * @brief Two events per digit slot: "digit on" at the start of the slot and
 *        "blank" after brightness/10 of the slot. The next event is scheduled
 *        first, so the shift register time does not accumulate as jitter.
 *        At 100% brightness there is a single event per slot.
 */
static void refresh_isr(void)
{
    if(isr_blank_pending)
    {
        /* End of the on-time: segments off, column and LED unchanged (as in TP1) */
        isr_blank_pending = false;
        pitRestartUs(PIT_CH_DISPLAY, isr_off_time);
        serial_out(0x00U, isr_column, isr_led);
    } else
    {
        /* Start of a new digit slot. The brightness is sampled once per slot,
         * so a change in the middle of a slot never produces a bad timing. */
        uint8_t level = duty;

        isr_column = (uint8_t)((isr_column + 1U) & (DISPLAY_COUNT - 1U));
        isr_led    = next_led(frame_status, isr_column, isr_led);

        if(level < BRIGHTNESS_STEPS)
        {
            uint32_t on_time = (DIGIT_PERIOD_US * level) / BRIGHTNESS_STEPS;

            isr_off_time      = DIGIT_PERIOD_US - on_time;
            isr_blank_pending = true;
            pitRestartUs(PIT_CH_DISPLAY, on_time);
        } else
        {
            pitRestartUs(PIT_CH_DISPLAY, DIGIT_PERIOD_US);
        }

        serial_out(frame_seg[isr_column], isr_column, isr_led);
    }
}

static uint8_t next_led(uint8_t status, uint8_t column, uint8_t current)
{
    uint8_t led;

    switch(status)
    {
        case FIRST_AND_SECOND_LED:
            led = (uint8_t)((column & 0x01U) + 1U);
            break;

        case SECOND_AND_THIRD_LED:
            led = (uint8_t)((column & 0x01U) + 2U);
            break;

        case FIRST_AND_THIRD_LED:
            led = (current == 1U) ? 3U : 1U;
            break;

        case ALL_LEDS_ON:
            led = ((current >= 3U) || (current == 0U)) ? 1U : (uint8_t)(current + 1U);
            break;

        default:
            /* ALL_LEDS_OFF, ONLY_FIRST_LED, ONLY_SECOND_LED, ONLY_THIRD_LED: the code is the LED */
            led = (status <= ONLY_THIRD_LED) ? status : 0U;
            break;
    }

    return led;
}

/**
 * @details Segment bitmask: bit0 = a, bit1 = b, bit2 = c, bit3 = d,
 *          bit4 = e, bit5 = f, bit6 = g, bit7 = decimal point.
 */
static uint8_t numberToSegments(uint8_t num, bool decimalPoint)
{
    static const uint8_t segments[] = {
        /*  0 */ 0x3F,  /* '0' */
        /*  1 */ 0x06,  /* '1' */
        /*  2 */ 0x5B,  /* '2' */
        /*  3 */ 0x4F,  /* '3' */
        /*  4 */ 0x66,  /* '4' */
        /*  5 */ 0x6D,  /* '5' / 'S' */
        /*  6 */ 0x7D,  /* '6' / 'G' */
        /*  7 */ 0x07,  /* '7' */
        /*  8 */ 0x7F,  /* '8' */
        /*  9 */ 0x6F,  /* '9' */
        /* 10 */ 0x70,  /* '|-' backspace */
        /* 11 */ 0x76,  /* 'H' */
        /* 12 */ 0x7C,  /* 'b' */
        /* 13 */ 0x39,  /* 'C' */
        /* 14 */ 0x50,  /* 'r' */
        /* 15 */ 0x1E,  /* 'J' */
        /* 16 */ 0x40,  /* '-' */
        /* 17 */ 0x5C,  /* 'o' */
        /* 18 */ 0x5E,  /* 'd' */
        /* 19 */ 0x06,  /* 'I' */
        /* 20 */ 0x54,  /* 'n' */
        /* 21 */ 0x71,  /* 'F' */
        /* 22 */ 0x73,  /* 'P' */
        /* 23 */ 0x77,  /* 'A' */
        /* 24 */ 0x78,  /* 't' */
        /* 25 */ 0x20,  /* '\'' */
        /* 26 */ 0x79,  /* 'E' */
        /* 27 */ 0x1C,  /* 'u' */
        /* 28 */ 0x00,  /* ' ' */
        /* 29 */ 0x3E,  /* 'U' */
        /* 30 */ 0x38,  /* 'L' */
        /* 31 */ 0x6E,  /* 'Y' */
    };

    if(num >= (sizeof(segments) / sizeof(segments[0])))
    {
        return decimalPoint ? 0x80U : 0x00U;
    }

    return decimalPoint ? (uint8_t)(segments[num] | 0x80U) : segments[num];
}
