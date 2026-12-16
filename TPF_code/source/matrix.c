/***************************************************************************//**
  @file     matrix.c
  @brief    8x8 LED matrix: frame buffer in logical coordinates over ws2812
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "matrix.h"
#include "board.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#if ((MATRIX_FIRST_LED_TOP != 0) && (MATRIX_FIRST_LED_TOP != 1)) || \
    ((MATRIX_FIRST_LED_RIGHT != 0) && (MATRIX_FIRST_LED_RIGHT != 1)) || \
    ((MATRIX_LINES_ARE_COLUMNS != 0) && (MATRIX_LINES_ARE_COLUMNS != 1)) || \
    ((MATRIX_SERPENTINE != 0) && (MATRIX_SERPENTINE != 1))
#error "The MATRIX_* layout switches in board.h must be 0 or 1"
#endif

_Static_assert(WS2812_LED_COUNT == (MATRIX_COLS * MATRIX_ROWS), "matrix size");
_Static_assert(WS2812_LED_COUNT <= 255U, "LED index must fit in uint8_t");

/* Length of one line of the chain and number of lines */
#if MATRIX_LINES_ARE_COLUMNS
#define LINE_LENGTH     MATRIX_ROWS
#else
#define LINE_LENGTH     MATRIX_COLS
#endif

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

/** Frame buffer, already in chain order (no mapping when sending) */
static rgb_t leds[WS2812_LED_COUNT];

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

bool matrix_init(void)
{
    matrix_clear();
    return ws2812_init();       /* also turns the LEDs off */
}

void matrix_clear(void)
{
    matrix_fill(RGB_BLACK);
}

void matrix_fill(rgb_t color)
{
    for(uint32_t i = 0; i < WS2812_LED_COUNT; i++)
    {
        leds[i] = color;
    }
}

void matrix_set(uint8_t col, uint8_t row, rgb_t color)
{
    if((col < MATRIX_COLS) && (row < MATRIX_ROWS))
    {
        leds[matrix_led_index(col, row)] = color;
    }
}

rgb_t matrix_get(uint8_t col, uint8_t row)
{
    if((col < MATRIX_COLS) && (row < MATRIX_ROWS))
    {
        return leds[matrix_led_index(col, row)];
    }
    return RGB_BLACK;
}

void matrix_fill_rect(uint8_t col, uint8_t row, uint8_t width, uint8_t height, rgb_t color)
{
    uint32_t col_end = (uint32_t)col + width;
    uint32_t row_end = (uint32_t)row + height;

    if(col_end > MATRIX_COLS)
    {
        col_end = MATRIX_COLS;
    }
    if(row_end > MATRIX_ROWS)
    {
        row_end = MATRIX_ROWS;
    }

    for(uint32_t r = row; r < row_end; r++)
    {
        for(uint32_t c = col; c < col_end; c++)
        {
            leds[matrix_led_index((uint8_t)c, (uint8_t)r)] = color;
        }
    }
}

void matrix_set_led(uint8_t index, rgb_t color)
{
    if(index < WS2812_LED_COUNT)
    {
        leds[index] = color;
    }
}

/**
 * Logical (col, row) -> distance from the corner of the first LED ->
 * (line, position in the line) -> chain index.
 */
uint8_t matrix_led_index(uint8_t col, uint8_t row)
{
    uint32_t x = MATRIX_FIRST_LED_RIGHT ? (MATRIX_COLS - 1U - col) : col;
    uint32_t y = MATRIX_FIRST_LED_TOP   ? (MATRIX_ROWS - 1U - row) : row;

#if MATRIX_LINES_ARE_COLUMNS
    uint32_t line = x;
    uint32_t pos  = y;
#else
    uint32_t line = y;
    uint32_t pos  = x;
#endif

    if(MATRIX_SERPENTINE && ((line & 1U) != 0U))
    {
        pos = LINE_LENGTH - 1U - pos;
    }

    return (uint8_t)((line * LINE_LENGTH) + pos);
}

bool matrix_show(void)
{
    return ws2812_show(leds);
}

bool matrix_wait(uint32_t timeout_ms)
{
    return ws2812_wait(timeout_ms);
}

void matrix_set_brightness(uint8_t brightness)
{
    ws2812_set_brightness(brightness);
}
