/***************************************************************************//**
  @file     matrix.h
  @brief    8x8 LED matrix: frame buffer in logical coordinates over ws2812
  @details  Coordinates as in the TPF statement:
              col 0..7 = columns 1..8 from LEFT to RIGHT
                         (0-1 floor 1, 2-3 floor 2, 4-5 floor 3, 6-7 system)
              row 0..7 from BOTTOM to TOP (occupancy grows upwards)
            The physical wiring order of the module (where DIN is, rows or
            columns, zigzag or not) is translated here, with the switches of
            board.h, so nothing above this layer depends on the module.

            Drawing only changes the frame buffer; matrix_show() sends it
            (DMA, it returns at once). The frame buffer has a single owner:
            the Vis thread. Nothing else draws (the App thread talks to Vis
            through its queue), so the buffer needs no mutex; the driver
            below is protected anyway.
 ******************************************************************************/

#ifndef MATRIX_H_
#define MATRIX_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>
#include "ws2812.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

typedef ws2812_rgb_t rgb_t;

#define RGB(r, g, b)        ((rgb_t){ (uint8_t)(r), (uint8_t)(g), (uint8_t)(b) })

#define RGB_BLACK           RGB(0, 0, 0)
#define RGB_WHITE           RGB(255, 255, 255)
#define RGB_RED             RGB(255, 0, 0)
#define RGB_GREEN           RGB(0, 255, 0)
#define RGB_BLUE            RGB(0, 0, 255)
#define RGB_YELLOW          RGB(255, 170, 0)
#define RGB_CYAN            RGB(0, 255, 255)
#define RGB_MAGENTA         RGB(255, 0, 255)
#define RGB_ORANGE          RGB(255, 80, 0)

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Initializes the driver (FTM, DMA) and leaves every LED off.
 * @note  Task level, after OSStart().
 */
bool matrix_init(void);

/** @brief Every LED off (frame buffer only). */
void matrix_clear(void);

/** @brief Every LED of one color (frame buffer only). */
void matrix_fill(rgb_t color);

/** @brief One LED. Out of range coordinates are ignored. */
void matrix_set(uint8_t col, uint8_t row, rgb_t color);

/** @brief Color in the frame buffer (black out of range). */
rgb_t matrix_get(uint8_t col, uint8_t row);

/**
 * @brief Rectangle with its bottom-left corner at (col, row), clipped to
 *        the matrix. Example: floor 2, persons 1 and 2 -> (2, 0, 2, 4).
 */
void matrix_fill_rect(uint8_t col, uint8_t row, uint8_t width, uint8_t height, rgb_t color);

/** @brief One LED by its position in the chain (0 = first after DIN). */
void matrix_set_led(uint8_t index, rgb_t color);

/** @brief Position in the chain of the LED at (col, row). */
uint8_t matrix_led_index(uint8_t col, uint8_t row);

/**
 * @brief Sends the frame buffer to the matrix (returns when the DMA starts).
 * @return false if the driver is not working.
 */
bool matrix_show(void);

/** @brief Waits until the last frame has completely gone out. */
bool matrix_wait(uint32_t timeout_ms);

/** @brief Global brightness 0..255 (see ws2812_set_brightness()). */
void matrix_set_brightness(uint8_t brightness);

/**
 * @brief Color scaled by f/255 (fades and dim versions of a color).
 */
static inline rgb_t rgb_scale(rgb_t c, uint8_t f)
{
    return RGB(((uint32_t)c.r * f + 127U) / 255U,
               ((uint32_t)c.g * f + 127U) / 255U,
               ((uint32_t)c.b * f + 127U) / 255U);
}

#endif /* MATRIX_H_ */
