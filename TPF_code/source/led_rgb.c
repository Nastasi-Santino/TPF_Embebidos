/***************************************************************************//**
  @file     led_rgb.c
  @brief    On-board RGB LED of the FRDM-K64F
 ******************************************************************************/

#include "led_rgb.h"
#include "gpio.h"
#include "board.h"

void led_rgb_INIT(void)
{
    gpioMode(PIN_LED_RED, OUTPUT);
    gpioMode(PIN_LED_GREEN, OUTPUT);
    gpioMode(PIN_LED_BLUE, OUTPUT);
    led_rgb_set(LED_OFF);
}

void led_rgb_set(led_color_t color)
{
    gpioWrite(PIN_LED_RED,   (color & LED_RED)   ? LED_ACTIVE : !LED_ACTIVE);
    gpioWrite(PIN_LED_GREEN, (color & LED_GREEN) ? LED_ACTIVE : !LED_ACTIVE);
    gpioWrite(PIN_LED_BLUE,  (color & LED_BLUE)  ? LED_ACTIVE : !LED_ACTIVE);
}
