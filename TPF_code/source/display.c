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

/* Scrolling text (iteration 6): written by the task in a critical section,
 * advanced by the ISR. Segments are precomputed, so the ISR only indexes. */
static uint8_t  scroll_seg[DISPLAY_SCROLL_MAX + DISPLAY_COUNT];
static volatile uint8_t scroll_len;         /**< 0: no scrolling */
static uint8_t  scroll_pos;                 /**< First character on the display */
static uint16_t scroll_countdown;           /**< Slots until the next step */

/** Slots of 2.5 ms */
#define SLOTS(ms)   ((uint16_t)(((ms) * 1000U) / DIGIT_PERIOD_US))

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
    scroll_len   = 0U;                  /* a static frame ends any scrolling text */
    CPU_CRITICAL_EXIT();
}

uint8_t display_ascii(char c)
{
    if((c >= '0') && (c <= '9'))
    {
        return (uint8_t)(c - '0');
    }
    switch(c)
    {
        case 'A': case 'a': return CH_a;
        case 'B': case 'b': return CH_b;
        case 'C':           return CH_C;
        case 'c':           return CH_c;
        case 'D': case 'd': return CH_d;
        case 'E': case 'e': return CH_E;
        case 'F': case 'f': return CH_F;
        case 'G': case 'g': return CH_G_FULL;
        case 'H': case 'K': case 'k': case 'X': case 'x': return CH_H;
        case 'h':           return CH_h;
        case 'I': case 'i': return CH_I;
        case 'J': case 'j': return KEY_ENTER;       /* the 'J' glyph */
        case 'L': case 'l': return CH_L;
        case 'M': case 'm': return CH_M;
        case 'N': case 'n': return CH_n;
        case 'O':           return 0U;              /* '0' */
        case 'o':           return CH_o;
        case 'P': case 'p': return CH_P;
        case 'Q': case 'q': return CH_q;
        case 'R': case 'r': return CH_r;
        case 'S': case 's': return CH_S;
        case 'T': case 't': return CH_t;
        case 'U': case 'V': case 'W': return CH_U;
        case 'u': case 'v': case 'w': return CH_u;
        case 'Y': case 'y': return CH_Y;
        case 'Z': case 'z': return 2U;
        case '-':           return CH_DASH;
        case '_':           return CH_UNDERSCORE;
        case '=':           return CH_EQUAL;
        case '\'':          return CH_APOSTROFE;
        default:            return CH_BLANK;
    }
}

void display_scroll(const char *text, uint8_t status)
{
    uint8_t seg[DISPLAY_SCROLL_MAX + DISPLAY_COUNT];
    uint8_t n = 0U;

    if(text == (const char *)0)
    {
        text = "";
    }

    for(const char *p = text; (*p != '\0') && (n < DISPLAY_SCROLL_MAX); p++)
    {
        if((*p == '.') && (n != 0U))
        {
            seg[n - 1U] |= 0x80U;           /* decimal point of the previous character */
            continue;
        }
        seg[n++] = numberToSegments(display_ascii(*p), false);
    }

    if(n <= DISPLAY_COUNT)
    {
        /* Fits: still, left aligned */
        CPU_SR_ALLOC();
        CPU_CRITICAL_ENTER();
        for(uint8_t i = 0; i < DISPLAY_COUNT; i++)
        {
            frame_seg[i] = (i < n) ? seg[i] : 0x00U;
        }
        frame_status = status;
        scroll_len   = 0U;
        CPU_CRITICAL_EXIT();
        return;
    }

    /* Gap of 4 blanks before it starts again */
    for(uint8_t i = 0; i < DISPLAY_COUNT; i++)
    {
        seg[n++] = 0x00U;
    }

    CPU_SR_ALLOC();
    CPU_CRITICAL_ENTER();
    for(uint8_t i = 0; i < n; i++)
    {
        scroll_seg[i] = seg[i];
    }
    for(uint8_t i = 0; i < DISPLAY_COUNT; i++)
    {
        frame_seg[i] = seg[i];
    }
    frame_status     = status;
    scroll_pos       = 0U;
    scroll_countdown = SLOTS(DISPLAY_SCROLL_HOLD_MS);
    scroll_len       = n;
    CPU_CRITICAL_EXIT();
}

uint32_t display_scroll_ms(const char *text)
{
    uint32_t n = 0U;

    for(const char *p = text; (p != (const char *)0) && (*p != '\0') && (n < DISPLAY_SCROLL_MAX); p++)
    {
        if(*p != '.')
        {
            n++;
        }
    }
    if(n <= DISPLAY_COUNT)
    {
        return 0U;
    }
    /* Hold, then until the last character leaves the left digit */
    return DISPLAY_SCROLL_HOLD_MS + (n * DISPLAY_SCROLL_STEP_MS);
}

void display_sleep(bool sleep)
{
    CPU_SR_ALLOC();

    CPU_CRITICAL_ENTER();
    if(sleep)
    {
        pitStop(PIT_CH_DISPLAY);
        isr_blank_pending = false;
        gpioWrite(PIN_OE, HIGH);        /* outputs of the 74HC595 disabled: every segment off */
    } else if(!pitIsRunning(PIT_CH_DISPLAY))
    {
        pitStart(PIT_CH_DISPLAY);       /* the next latch enables the outputs again */
    } else
    {
        /* already on */
    }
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

        /* Scrolling text: one step every DISPLAY_SCROLL_STEP_MS (counted in slots) */
        if(scroll_len != 0U)
        {
            if(--scroll_countdown == 0U)
            {
                scroll_countdown = SLOTS(DISPLAY_SCROLL_STEP_MS);
                scroll_pos = (uint8_t)((scroll_pos + 1U) % scroll_len);
            }
            frame_seg[isr_column] = scroll_seg[(scroll_pos + isr_column) % scroll_len];
        }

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
        /* 32 */ 0x58,  /* 'c' */
        /* 33 */ 0x74,  /* 'h' */
        /* 34 */ 0x3D,  /* 'G' */
        /* 35 */ 0x37,  /* 'M' (wide n) */
        /* 36 */ 0x67,  /* 'q' */
        /* 37 */ 0x08,  /* '_' */
        /* 38 */ 0x48,  /* '=' */
    };

    if(num >= (sizeof(segments) / sizeof(segments[0])))
    {
        return decimalPoint ? 0x80U : 0x00U;
    }

    return decimalPoint ? (uint8_t)(segments[num] | 0x80U) : segments[num];
}
