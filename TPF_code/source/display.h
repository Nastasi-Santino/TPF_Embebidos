/***************************************************************************//**
  @file     display.h
  @brief    4-digit 7-segment display and status LEDs (display board)
  @details  RTOS version. In TP1 print() had to be called on every pass of
            the main loop, and it only refreshed one column when the PISR set
            a flag (polling). Now:
              - The multiplexing and the brightness PWM run in the PIT0 ISR,
                independently of the application.
              - display_print() is called only when the content changes. It
                builds the four digits and publishes them to the ISR inside a
                short critical section (5 bytes).
            The rendering rules (EDITING / COMPLETE modes, private input,
            selection with decimal point, status LED combinations) are the
            same as in TP1.
 ******************************************************************************/

#ifndef DISPLAY_H_
#define DISPLAY_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define DISPLAY_COUNT       4U    /**< Number of 7-segment digits */
#define REFRESH_RATE_HZ     100U  /**< Full display refresh frequency */
#define DISPLAY_SCROLL_STEP_MS  300U    /**< Scrolling text: one character every 300 ms */
#define DISPLAY_SCROLL_HOLD_MS  600U    /**< ... after showing the first 4 for 600 ms */
#define DISPLAY_SCROLL_MAX      48U     /**< Longest scrolling text (characters) */

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/**
 * @brief Indicator LED activation combination modes.
 */
enum
{
    ALL_LEDS_OFF,          /**< Turn off all auxiliary status LEDs */
    ONLY_FIRST_LED,        /**< Illuminate only the 1st status LED */
    ONLY_SECOND_LED,       /**< Illuminate only the 2nd status LED */
    ONLY_THIRD_LED,        /**< Illuminate only the 3rd status LED */
    FIRST_AND_SECOND_LED,  /**< Alternating multiplex mode for 1st and 2nd LEDs */
    SECOND_AND_THIRD_LED,  /**< Alternating multiplex mode for 2nd and 3rd LEDs */
    FIRST_AND_THIRD_LED,   /**< Alternating multiplex mode for 1st and 3rd LEDs */
    ALL_LEDS_ON            /**< Multiplex mode illuminating all three status LEDs */
};

/**
 * @brief Brightness levels (10% to 100%).
 */
enum
{
    TEN_PERCENT_BRIGTHNESS = 1,
    TWENTY_PERCENT_BRIGTHNESS,
    THIRTY_PERCENT_BRIGTHNESS,
    FORTY_PERCENT_BRIGTHNESS,
    FIFTY_PERCENT_BRIGTHNESS,
    SIXTY_PERCENT_BRIGTHNESS,
    SEVENTY_PERCENT_BRIGTHNESS,
    EIGHTY_PERCENT_BRIGTHNESS,
    NINETY_PERCENT_BRIGTHNESS,
    HUNDRED_PERCENT_BRIGTHNESS
};

/**
 * @brief Display rendering modes.
 */
enum
{
    EDITING,  /**< Input mode: last digits plus the current selection (with decimal point) */
    COMPLETE  /**< Message mode: 4 characters per row */
};

/*******************************************************************************
 * CHARACTER CODES (index of the segment table)
 * In TP1 these were one-letter macros (b, d, a, t...), which collide with any
 * variable of the same name. They now have the CH_ prefix.
 ******************************************************************************/

/* Encoder selection actions (the glyph index doubles as the action code) */
#define KEY_BACKSPACE        10  /**< Delete last digit      (glyph "|-") */
#define KEY_CLEAR            11  /**< Clear active buffer    (glyph "H")  */
#define KEY_BRIGHTNESS       12  /**< Brightness adjustment  (glyph "b")  */
#define KEY_CHANGE_PASS      13  /**< Change password        (glyph "C")  */
#define KEY_CANCEL           14  /**< Cancel                 (glyph "r")  */
#define KEY_ENTER            15  /**< Confirm                (glyph "J")  */

#define CH_r          14  /**< 'r' */
#define CH_H          11  /**< 'H' */
#define CH_b          12  /**< 'b' */
#define CH_C          13  /**< 'C' */
#define CH_G          6   /**< 'G' (same as '6') */
#define CH_o          17  /**< 'o' */
#define CH_d          18  /**< 'd' */
#define CH_X          11  /**< 'X' (shown as 'H') */
#define CH_DASH       16  /**< '-' */
#define CH_I          19  /**< 'I' */
#define CH_l          19  /**< 'l' (same as 'I') */
#define CH_n          20  /**< 'n' */
#define CH_F          21  /**< 'F' */
#define CH_P          22  /**< 'P' */
#define CH_S          5   /**< 'S' (same as '5') */
#define CH_a          23  /**< 'A' */
#define CH_t          24  /**< 't' */
#define CH_APOSTROFE  25  /**< '\'' */
#define CH_E          26  /**< 'E' */
#define CH_u          27  /**< 'u' (new) */
#define CH_BLANK      28  /**< ' ' (new) */
#define CH_U          29  /**< 'U' (new) */
#define CH_L          30  /**< 'L' (new) */
#define CH_Y          31  /**< 'Y' (iteration 5: "bYE") */
/* Iteration 6: letters for the scrolling text */
#define CH_c          32  /**< 'c' */
#define CH_h          33  /**< 'h' */
#define CH_G_FULL     34  /**< 'G' without the middle segment (CH_G is a '6') */
#define CH_M          35  /**< 'M' drawn as a wide 'n' */
#define CH_q          36  /**< 'q' */
#define CH_UNDERSCORE 37  /**< '_' */
#define CH_EQUAL      38  /**< '=' */

/** OR-ed with a character code in COMPLETE mode: lights the decimal point */
#define CH_DP         0x80U

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Initializes the shift registers and starts the refresh ISR (PIT0).
 * @return true on success.
 */
bool display_INIT(void);

/**
 * @brief Sets the displayed content.
 * @details Thread-safe: the new frame is published to the refresh ISR in a
 *          short critical section. Call it only when something changes.
 * @param data Character codes (may be NULL if data_length is 0).
 * @param data_length Number of valid characters in data.
 * @param selection Character shown in the cursor position (EDITING mode).
 * @param mode EDITING or COMPLETE.
 * @param private true to replace the entered characters by dashes.
 * @param row Group of 4 characters shown in COMPLETE mode.
 * @param status Status LED combination.
 */
void display_print(const uint8_t *data, uint8_t data_length,
                   uint8_t selection, uint8_t mode, bool private, uint8_t row, uint8_t status);

/**
 * @brief Iteration 6: scrolling text. The text enters from the right and
 *        moves one character every DISPLAY_SCROLL_STEP_MS, then starts again
 *        after a gap, until the next display_print() or display_scroll().
 *        The refresh ISR moves it: the task only publishes the text once.
 *        Texts of up to 4 characters are shown still.
 * @param text ASCII (upper or lower case, digits, space, '-', '.' lights the
 *        decimal point of the previous character). Letters the display
 *        cannot draw are approximated (M, N, K, V, W, X, Z).
 * @param status Status LED combination.
 */
void display_scroll(const char *text, uint8_t status);

/**
 * @brief Time to show the whole text once (to size the state durations).
 */
uint32_t display_scroll_ms(const char *text);

/**
 * @brief Character code of an ASCII character (for display_print()).
 */
uint8_t display_ascii(char c);

/**
 * @brief Iteration 6, rest mode: true turns the display off (outputs
 *        disabled, refresh interrupt stopped); false turns it back on.
 */
void display_sleep(bool sleep);

/**
 * @brief Sets the brightness (software PWM).
 * @param brightness Level from TEN_PERCENT_BRIGTHNESS (1) to HUNDRED_PERCENT_BRIGTHNESS (10).
 */
void display_setBrightness(uint8_t brightness);

/**
 * @brief Current brightness level (1..10).
 */
uint8_t display_getBrightness(void);

#endif /* DISPLAY_H_ */
