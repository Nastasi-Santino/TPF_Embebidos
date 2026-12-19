/***************************************************************************//**
  @file     vis.h
  @brief    Visualization thread
  @details  Second thread required by the TPF. The application thread sends
            it events through a uC/OS-III message queue and never waits for
            it (posting is non-blocking). Vis is the only owner of the
            outputs it drives: the RGB LED of the FRDM and the WS2812B
            matrix (driver ws2812 + matrix, by DMA).

            Matrix layout (TPF 1.3), logical columns 1..8:
              1-2 floor 1, 3-4 floor 2, 5-6 floor 3: occupancy. Each person
                  is 2 rows (both columns of the floor), lit from the bottom
                  up, 4 persons at most (VIS_FLOOR_CAPACITY).
              7-8 system: the same feedback as the RGB LED (access granted,
                  wrong PIN, invalid card, floor full...), blue while an
                  administrator is logged in.

            Colors (TPF 3.1.a and 3.1.b), selectable at run time:
              VIS_COLORS_FLOOR  each floor in its own color
              VIS_COLORS_LEVEL  the bar takes the color of its occupancy
                                level: 1 green, 2 yellow, 3 orange, 4 red
              VIS_COLORS_MIXED  left column: floor color; right column:
                                level color (both at once)

            Animations (TPF 3.1.c): a new person falls from the top of its
            floor to its place and lands with a white flash; the bar takes
            the color of the new level; a floor that becomes full blinks and
            then keeps breathing; a person who leaves (iteration 5) flashes
            and rises out of the top of the matrix; a person who cannot
            enter because the floor is full makes the bar blink red; a reset
            drains the bars from the top; the occupancy restored from flash
            at start-up fills the bars from the bottom once the self-test
            ends.

            The occupancy itself (the counters) belongs to the application
            thread: every message carries the absolute count, so Vis never
            drifts even if a message were lost, plus the cause of the change
            (entry, exit, or set), which only selects the animation.

            Hotplug (TPF 3.3.e): the matrix is redrawn whole at least every
            250 ms, so it recovers by itself when it is plugged back. With
            the feedback wire (WS2812_PIN_FEEDBACK in board.h, disabled by
            default) Vis also detects it: disconnection -> magenta blinks on
            the RGB LED and a probe frame every 100 ms; reconnection -> the
            "ok" pattern and an immediate full frame.

            The message travels by value inside the queue pointer (as in the
            uC/OS-III manual, chapter 15), so there is no buffer to keep in
            scope and no memory to release.
            Iteration 6: rest mode (the bars stay, at the lowest brightness,
            redrawn once a second; the RGB LED off) and a check-in with the
            monitor on every pass of the loop.
 ******************************************************************************/

#ifndef VIS_H_
#define VIS_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define VIS_QUEUE_SIZE          8U

#define VIS_FLOORS              3U      /**< Floors 1..3 */
#define VIS_FLOOR_CAPACITY      4U      /**< 8 rows / 2 rows per person (TPF 1.3) */

#define VIS_BRIGHTNESS_MAX      8U      /**< Matrix brightness levels: 0 (off) .. 8 */
#define VIS_BRIGHTNESS_MIN      1U      /**< Lowest level the administrator can choose */
#define VIS_BRIGHTNESS_DEFAULT  5U

/** Cause of an occupancy change (VIS_OCC_ARG): selects the animation */
#define VIS_OCC_IN      0U      /**< Someone entered: arrival animation */
#define VIS_OCC_OUT     1U      /**< Someone left (or was deleted while inside): leaving animation */
#define VIS_OCC_SET     2U      /**< Reset or restored from flash: the bar drains or fills */

/** Argument of VIS_EV_OCCUPANCY: persons 0..4 (bits 0-3), floor 1..3 (bits 4-5), cause (bits 6-7) */
#define VIS_OCC_ARG(floor, count, how) \
    ((uint8_t)((((uint32_t)(how) & 0x03U) << 6) | (((uint32_t)(floor) & 0x03U) << 4) | ((uint32_t)(count) & 0x0FU)))

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

typedef enum
{
    VIS_EV_NONE = 0,
    VIS_EV_ACCESS_GRANTED,  /**< arg: floor of the user (0 = none) */
    VIS_EV_WRONG_PIN,       /**< arg: consecutive failed attempts */
    VIS_EV_ID_UNKNOWN,      /**< ID not registered */
    VIS_EV_CARD_INVALID,    /**< Swipe with parity/LRC error */
    VIS_EV_USER_BLOCKED,    /**< ID blocked after 3 wrong PINs */
    VIS_EV_ADMIN_ENTER,     /**< Administrator session started */
    VIS_EV_ADMIN_EXIT,      /**< Administrator session ended */
    VIS_EV_CONFIG_OK,       /**< User added/deleted, password changed, counters reset */
    VIS_EV_ERROR,           /**< Storage error, database full, ID already used */
    VIS_EV_BRIGHTNESS,      /**< arg: matrix brightness level 0..VIS_BRIGHTNESS_MAX */
    VIS_EV_OCCUPANCY,       /**< arg: VIS_OCC_ARG(floor, persons, cause) */
    VIS_EV_FLOOR_FULL,      /**< arg: floor 1..3 (access refused: no room) */
    VIS_EV_COLOR_MODE,      /**< arg: vis_colors_t */
    VIS_EV_REST,            /**< Iteration 6. arg: 1 rest mode (matrix dimmed, RGB LED off), 0 awake */
    VIS_EV_FAULT,           /**< Iteration 6: fault injection, Vis blocks forever (console "falla bloquear") */

    VIS_EV_COUNT
} vis_event_t;

/** How the occupancy bars are colored */
typedef enum
{
    VIS_COLORS_FLOOR = 0,   /**< Each floor in its color (3.1.a) */
    VIS_COLORS_LEVEL,       /**< Color of the occupancy level (3.1.b) */
    VIS_COLORS_MIXED,       /**< Left column floor, right column level */

    VIS_COLORS_COUNT
} vis_colors_t;

#define VIS_COLORS_DEFAULT      VIS_COLORS_MIXED

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Creates the message queue and initializes the RGB LED and the
 *        matrix (FTM3 + DMA; it leaves the matrix dark).
 * @note  Call from task level after OSStart(), before creating the thread.
 * @return true on success. If the matrix fails, the thread still runs and
 *         keeps driving the RGB LED.
 */
bool Vis_Init(void);

/**
 * @brief Visualization thread body (pass it to OSTaskCreate()).
 */
void Vis_Task(void *p_arg);

/**
 * @brief Sends an event to the visualization thread. Never blocks.
 * @return false if the queue was full (the event is dropped).
 */
bool Vis_Post(vis_event_t event, uint8_t arg);

#endif /* VIS_H_ */
