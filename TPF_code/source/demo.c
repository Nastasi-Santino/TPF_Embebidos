/***************************************************************************//**
  @file     demo.c
  @brief    Demo mode: a scripted sequence of virtual users (iteration 6)
 ******************************************************************************/

#include "demo.h"
#include <string.h>

/* Timing of the virtual hand on the encoder */
#define ROTATE_MS       70U
#define PRESS_MS        200U

typedef enum
{
    STEP_TEXT,          /**< Scrolling message */
    STEP_SWIPE,         /**< Card: the text is its ID */
    STEP_PRESS,         /**< One press (accept the ID) */
    STEP_PIN,           /**< Digits with the encoder + ENTER */
    STEP_END
} step_kind_t;

typedef struct
{
    step_kind_t kind;
    const char *s;
    uint16_t    after_ms;   /**< Wait once the step is done */
} step_t;

/* Demo database: 3 persons start inside (one on floor 2, three on floor 3) */
static const demo_user_t users[] = {
    { {0, 0, 0, 0, 0, 0, 0, 0}, "93710", 0U, false },   /* placeholder administrator */
    { {1, 1, 1, 1, 1, 1, 1, 1}, "1111",  1U, false },
    { {2, 2, 2, 2, 2, 2, 2, 2}, "2222",  1U, false },
    { {3, 3, 3, 3, 3, 3, 3, 3}, "3333",  2U, true  },
    { {4, 4, 4, 4, 4, 4, 4, 4}, "4444",  3U, true  },
    { {5, 5, 5, 5, 5, 5, 5, 5}, "5555",  3U, true  },
    { {6, 6, 6, 6, 6, 6, 6, 6}, "6666",  3U, true  },
    { {7, 7, 7, 7, 7, 7, 7, 7}, "7777",  3U, false },
    { {8, 8, 8, 8, 8, 8, 8, 8}, "8888",  3U, false },
};

/* The script (about a minute). The waits cover the state that each step
 * leaves behind: 5 s of open latch, the scrolling messages. */
static const step_t script[] = {
    { STEP_TEXT,  "MODO DEMO",       4200U },
    /* someone enters floor 1 */
    { STEP_SWIPE, "11111111",        1500U },
    { STEP_PRESS, 0,                 2400U },
    { STEP_PIN,   "1111",            5500U },     /* the latch stays open 5 s */
    /* wrong PIN, then the right one: floor 3 becomes full */
    { STEP_SWIPE, "77777777",        1500U },
    { STEP_PRESS, 0,                 2400U },
    { STEP_PIN,   "7770",            1600U },
    { STEP_PIN,   "7777",            5500U },
    /* floor 3 is full: refused */
    { STEP_SWIPE, "88888888",        1500U },
    { STEP_PRESS, 0,                 2400U },
    { STEP_PIN,   "8888",            5000U },
    /* a card that is not registered */
    { STEP_SWIPE, "99999999",        6200U },
    /* someone leaves floor 3 */
    { STEP_SWIPE, "44444444",        1500U },
    { STEP_PRESS, 0,                 2400U },
    { STEP_PIN,   "4444",            5500U },
    { STEP_TEXT,  "FIN DE LA DEMO",  5000U },
    { STEP_END,   0,                 0U    },
};

/* Expansion state */
static uint8_t  step_index;
static uint8_t  digit_index;        /**< STEP_PIN: digit being entered */
static uint8_t  rotations_left;     /**< STEP_PIN: detents left for this digit */
static uint8_t  pin_phase;          /**< 0 rotating, 1 pressing the digit, 2 ENTER */

void demo_rewind(void)
{
    step_index = 0U;
    digit_index = 0U;
    rotations_left = 0U;
    pin_phase = 0U;
}

const demo_user_t *demo_users(uint8_t *count)
{
    if(count != (uint8_t *)0)
    {
        *count = (uint8_t)(sizeof(users) / sizeof(users[0]));
    }
    return users;
}

/**
 * @brief Next input of a PIN step: for each digit d, d detents clockwise
 *        (the selection starts at 0 after every digit) and a press; then
 *        ENTER: with 4 digits one detent counter-clockwise (0 -> ENTER) and
 *        a press, with 5 the selection is already on ENTER.
 * @return true when the step is complete (after the last input).
 */
static bool pin_input(const char *pin, demo_act_t *act)
{
    uint8_t len = (uint8_t)strlen(pin);

    if(digit_index < len)
    {
        if(pin_phase == 0U)
        {
            rotations_left = (uint8_t)(pin[digit_index] - '0');
            pin_phase = 1U;
        }
        if(rotations_left != 0U)
        {
            rotations_left--;
            act->kind = DEMO_ACT_RIGHT;
            act->delay_ms = ROTATE_MS;
            return false;
        }
        act->kind = DEMO_ACT_PRESS;
        act->delay_ms = PRESS_MS;
        digit_index++;
        pin_phase = 0U;
        return false;
    }

    /* ENTER */
    if((len == 4U) && (pin_phase == 0U))
    {
        pin_phase = 2U;
        act->kind = DEMO_ACT_LEFT;
        act->delay_ms = ROTATE_MS;
        return false;
    }
    act->kind = DEMO_ACT_PRESS;
    digit_index = 0U;
    pin_phase = 0U;
    return true;
}

bool demo_next(demo_act_t *act)
{
    const step_t *st;

    if(act == (demo_act_t *)0)
    {
        return false;
    }

    memset(act, 0, sizeof(*act));
    st = &script[step_index];

    switch(st->kind)
    {
        case STEP_TEXT:
            act->kind = DEMO_ACT_TEXT;
            act->text = st->s;
            act->delay_ms = st->after_ms;
            step_index++;
            return true;

        case STEP_SWIPE:
        {
            uint8_t n = (uint8_t)strlen(st->s);

            act->kind = DEMO_ACT_SWIPE;
            for(uint8_t i = 0; (i < n) && (i < 8U); i++)
            {
                act->pan[i] = (uint8_t)(st->s[i] - '0');
            }
            /* the PAN of a card is longer than the ID: 8 more digits */
            for(uint8_t i = 8U; i < 16U; i++)
            {
                act->pan[i] = (uint8_t)(i - 7U);
            }
            act->pan_length = 16U;
            act->delay_ms = st->after_ms;
            step_index++;
            return true;
        }

        case STEP_PRESS:
            act->kind = DEMO_ACT_PRESS;
            act->delay_ms = st->after_ms;
            step_index++;
            return true;

        case STEP_PIN:
            if(pin_input(st->s, act))
            {
                act->delay_ms = st->after_ms;
                step_index++;
            }
            return true;

        case STEP_END:
        default:
            act->kind = DEMO_ACT_END;
            return false;
    }
}
