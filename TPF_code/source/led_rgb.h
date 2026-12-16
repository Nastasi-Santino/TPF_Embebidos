/***************************************************************************//**
  @file     led_rgb.h
  @brief    On-board RGB LED of the FRDM-K64F
  @details  Used by the visualization thread for system feedback (the same
            color is shown on columns 7-8 of the WS2812B matrix).
            Only the visualization thread uses it: no locking needed.
 ******************************************************************************/

#ifndef LED_RGB_H_
#define LED_RGB_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

typedef enum
{
    LED_OFF     = 0,
    LED_RED     = 1 << 0,
    LED_GREEN   = 1 << 1,
    LED_BLUE    = 1 << 2,
    LED_YELLOW  = LED_RED | LED_GREEN,
    LED_MAGENTA = LED_RED | LED_BLUE,
    LED_CYAN    = LED_GREEN | LED_BLUE,
    LED_WHITE   = LED_RED | LED_GREEN | LED_BLUE
} led_color_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

void led_rgb_INIT(void);
void led_rgb_set(led_color_t color);

#endif /* LED_RGB_H_ */
