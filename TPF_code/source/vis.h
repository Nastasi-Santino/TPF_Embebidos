/***************************************************************************//**
  @file     vis.h
  @brief    Visualization thread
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

/* Cause of an occupancy change (VIS_OCC_ARG): selects the animation */
#define VIS_OCC_IN      0U      /**< Someone entered: arrival animation */
#define VIS_OCC_OUT     1U      /**< Someone left (or was deleted while inside): leaving animation */
#define VIS_OCC_SET     2U      /**< Reset or restored from flash: the bar drains or fills */

/* Argument of VIS_EV_OCCUPANCY: persons 0..4 (bits 0-3), floor 1..3 (bits 4-5), cause (bits 6-7) */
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
    VIS_EV_REST,            /**< arg: 1 rest mode (matrix dimmed, RGB LED off), 0 awake */
    VIS_EV_FAULT,           /**< Fault injection, Vis blocks forever (console "falla bloquear") */

    VIS_EV_COUNT
} vis_event_t;

/* How the occupancy bars are colored */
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
 * @brief Creates the queue and initializes the RGB LED and the matrix
 * @return true on success
 */
bool Vis_Init(void);

/**
 * @brief Visualization thread body (pass it to OSTaskCreate())
 */
void Vis_Task(void *p_arg);

/**
 * @brief Sends an event to the visualization thread
 * @return False if the queue was full (the event is dropped)
 */
bool Vis_Post(vis_event_t event, uint8_t arg);

#endif /* VIS_H_ */
