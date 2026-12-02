/***************************************************************************//**
  @file     vis.h
  @brief    Visualization thread
  @details  Second thread required by the TPF. The application thread sends
            it events through a uC/OS-III message queue and never waits for
            it (posting is non-blocking). In this first iteration the events
            are shown on the on-board RGB LED; in the next one the same
            thread will drive the WS2812B matrix (floor occupancy in columns
            1-6, system feedback in columns 7-8) by DMA.

            The message travels by value inside the queue pointer (as in the
            uC/OS-III manual, chapter 15), so there is no buffer to keep in
            scope and no memory to release.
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

#define VIS_QUEUE_SIZE      8U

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
    VIS_EV_CONFIG_OK,       /**< User added/deleted, password changed */
    VIS_EV_ERROR,           /**< Storage error, database full, ID already used */

    VIS_EV_COUNT
} vis_event_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Creates the message queue and initializes the output hardware.
 * @note  Call from task level after OSInit(), before creating the thread.
 * @return true on success.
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
