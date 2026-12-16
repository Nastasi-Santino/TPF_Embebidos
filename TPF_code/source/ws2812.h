/***************************************************************************//**
  @file     ws2812.h
  @brief    WS2812B LED chain driver: FTM3 PWM + eDMA, for uC/OS-III
  @details  One PWM period per bit: FTM3 channel 0 drives DIN (through the
            74HCT245) and its duty cycle encodes the bit; FTM3 channel 1 is a
            compare without pin whose match, early in every period, requests
            the DMA that writes the duty cycle of the next bit. A frame is
            sent with no CPU at all: one interrupt at the end (DMA major
            loop), whose callback posts a semaphore.

            Frame in memory (one slot = one PWM period = one bit):
              [lead 0] [64 LEDs x 24 bits, G R B, MSB first] [probe 24 bits]
              [reset: line low >= WS2812_RESET_US]
            The probe bits only exist with WS2812_PIN_FEEDBACK (board.h).

            Every frame goes through: gamma correction -> global brightness
            -> current limiter (board.h, WS2812_CURRENT_LIMIT_MA) -> bits.
            The caller keeps its colors untouched: brightness changes and the
            limiter never require redrawing.

            Threads: every function may be called from any task (a mutex
            serializes them); none from an ISR. ws2812_show() does not wait
            for the frame: it encodes, starts the DMA and returns (the
            caller can draw the next frame meanwhile). If a frame is still
            being sent it first waits for it, with a timeout.
 ******************************************************************************/

#ifndef WS2812_H_
#define WS2812_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>
#include "board.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

/* Bit timing (WS2812B datasheet): period 1.25 us +-600 ns, T0H 0.4 us and
 * T1H 0.8 us +-150 ns. Converted to FTM ticks at init from the bus clock:
 * 50 MHz -> period 63 ticks (1.26 us), T0H 20 (400 ns), T1H 40 (800 ns). */
#define WS2812_T_BIT_NS             1250U
#define WS2812_T0H_NS               400U
#define WS2812_T1H_NS               800U
#define WS2812_TRIGGER_TICK         2U      /**< DMA request: 2 ticks after the period starts */

/* Current model used by the limiter (on the safe side: a WS2812B draws
 * about 12-20 mA per color at 255 and ~1 mA with the LEDs off). */
#define WS2812_MA_PER_CHANNEL       20U     /**< mA of one color at 255 */
#define WS2812_IDLE_MA_PER_LED      1U      /**< mA of one controller with its LEDs off */

#ifndef WS2812_GAMMA
#define WS2812_GAMMA                1       /**< 1: gamma 2.2 (perceptually linear fades) */
#endif
#ifndef WS2812_DEFAULT_BRIGHTNESS
#define WS2812_DEFAULT_BRIGHTNESS   64U     /**< 0..255, proportional to the current */
#endif
#define WS2812_TIMEOUT_MS           10U     /**< A frame lasts ~2.3 ms */

/* Order of the colors on the wire: 0 = G, R, B (WS2812B datasheet);
 * 1 = R, G, B (some clones). The self-test shows it: red and green swapped. */
#ifndef WS2812_ORDER_RGB
#define WS2812_ORDER_RGB            0
#endif

/* 0: the DMA writes CnV with 16-bit accesses (buffer of uint16_t, 3.6 KB).
 * 1: 32-bit accesses (buffer of uint32_t, 7.2 KB). Only needed if the K64
 *    did not accept 16-bit writes to FTM3_C0V (to check in the lab). */
#ifndef WS2812_DMA_32BIT
#define WS2812_DMA_32BIT            0
#endif

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/** Color of one LED, 8 bits per channel (the driver sends it as G, R, B) */
typedef struct
{
    uint8_t r;
    uint8_t g;
    uint8_t b;
} ws2812_rgb_t;

/** Presence of the chain (only detectable with WS2812_PIN_FEEDBACK) */
typedef enum
{
    WS2812_PRESENCE_UNKNOWN = 0,    /**< No feedback wire, or no frame sent yet */
    WS2812_PRESENCE_PRESENT,        /**< The probe bits came out of the last LED */
    WS2812_PRESENCE_ABSENT          /**< Two frames in a row without probe bits */
} ws2812_presence_t;

/** Driver counters and measurements (for the debugger, the LEEME and tests) */
typedef struct
{
    uint32_t          frames;           /**< Frames sent completely */
    uint32_t          dma_errors;       /**< Frames ended by a DMA error */
    uint32_t          timeouts;         /**< Frames that never ended (aborted) */
    uint32_t          limited_frames;   /**< Frames dimmed by the current limiter */
    uint16_t          current_ma;       /**< Estimated current of the last frame */
    uint16_t          bit_ns;           /**< Actual bit period */
    uint16_t          encode_us_last;   /**< CPU time of the last encode */
    uint16_t          encode_us_max;    /**< Worst CPU time of an encode */
    ws2812_presence_t presence;
    uint32_t          presence_changes; /**< Connections + disconnections seen */
} ws2812_status_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Configures FTM3, the DMA channel and the pin, and turns every LED
 *        off (after a reset of the K64 the LEDs keep the last frame).
 * @note  Task level, after OSStart() (it waits for the first frame).
 *        Calling it again does nothing.
 * @return true on success. false if the configuration failed (then every
 *         other function returns false) or if that first frame did not go
 *         out: ws2812_get_status() tells why (timeouts: the DMA receives no
 *         requests; dma_errors: the DMA cannot write CnV).
 */
bool ws2812_init(void);

/**
 * @brief Sends a frame. Returns as soon as the DMA is started.
 * @param leds WS2812_LED_COUNT colors in chain order (leds[0] = first LED
 *        after DIN). Copied while encoding: free to change on return.
 * @return false if the driver is not initialized or the DMA could not start.
 *         A previous frame that never ended (timeout) is aborted and
 *         counted, and this one is sent anyway.
 */
bool ws2812_show(const ws2812_rgb_t leds[WS2812_LED_COUNT]);

/**
 * @brief Waits until the frame being sent has completely gone out
 *        (including the reset time), blocking the calling task.
 * @return true if no frame is pending; false on timeout.
 */
bool ws2812_wait(uint32_t timeout_ms);

/**
 * @brief Global brightness, applied from the next frame on.
 * @param brightness 0 (off) .. 255 (no dimming). Proportional to the LED
 *        current; the current limiter may still dim a frame further.
 */
void ws2812_set_brightness(uint8_t brightness);

uint8_t ws2812_get_brightness(void);

/**
 * @brief Presence of the matrix as seen by the last frames (hotplug).
 */
ws2812_presence_t ws2812_get_presence(void);

/**
 * @brief Copies the driver counters and measurements.
 */
void ws2812_get_status(ws2812_status_t *status);

#endif /* WS2812_H_ */
