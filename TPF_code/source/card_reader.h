/***************************************************************************//**
  @file     card_reader.h
  @brief    Magnetic stripe card reader driver (RTOS)
  @details  The bit capture is the same as in TP1 (ENABLE and CLOCK edge
            interrupts). In TP1 the application polled data_ready(); now the
            ENABLE rising edge posts a semaphore owned by the driver.

            Buffer ownership (ISR <-> task, without disabling interrupts):
              - The ISR only starts a new capture when the previous one has
                been released.
              - When a swipe ends, the ISR marks the buffer as captured and
                posts the semaphore. From then on the buffer belongs to the
                task until it calls card_reader_Read() or card_reader_Discard().
 ******************************************************************************/

#ifndef CARD_READER_H_
#define CARD_READER_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>
#include <os.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define TRACK2_MAX_PAN_LENGTH          19U
#define TRACK2_DATE_LENGTH              4U
#define TRACK2_SERVICE_CODE_LENGTH      3U

#define TRACK2_MAX_ADDITIONAL_LENGTH   28U

#define TRACK2_MAX_CHARACTERS          40U

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

typedef struct
{
    uint8_t pan[TRACK2_MAX_PAN_LENGTH];
    uint8_t pan_length;
    uint8_t expiration_date[TRACK2_DATE_LENGTH];
    uint8_t service_code[TRACK2_SERVICE_CODE_LENGTH];
    uint8_t additional_data[TRACK2_MAX_ADDITIONAL_LENGTH];
    uint8_t additional_length;
} track2_card_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Configures pins, interrupts and the "swipe captured" semaphore.
 * @note  Must be called from task level after OSInit().
 * @return true on success.
 */
bool card_reader_INIT(void);

/**
 * @brief Semaphore posted when a swipe has been captured (for OSPendMulti()).
 */
OS_SEM *card_reader_Semaphore(void);

/**
 * @brief Decodes the captured swipe (Track 2) and releases the buffer.
 * @param card Output structure.
 * @return true if the frame passed the parity and LRC checks.
 */
bool card_reader_Read(track2_card_t *card);

/**
 * @brief Releases the captured swipe without decoding it.
 */
void card_reader_Discard(void);

/**
 * @brief Iteration 6 (demo mode): a virtual swipe. Builds the Track 2 bit
 *        stream a real card would produce (start sentinel, PAN, separator,
 *        expiry, service code, end sentinel, LRC, odd parity per character)
 *        into the capture buffer and posts the semaphore, as the ISR does at
 *        the end of a swipe. The normal decoder reads it.
 * @return false if a real swipe is in progress or not consumed yet.
 */
bool card_reader_Inject(const uint8_t *pan, uint8_t pan_length);

/**
 * @brief true if the swipe waiting to be read came from card_reader_Inject().
 */
bool card_reader_WasInjected(void);

/**
 * @brief true if the swipe waiting to be read came from card_reader_Inject().
 */
bool card_reader_WasInjected(void);

/**
 * @brief Blocks until a swipe is captured or the timeout expires.
 * @param timeout_ticks OS ticks (0 = forever).
 * @return true if a swipe is waiting to be read.
 */
bool card_reader_Wait(OS_TICK timeout_ticks);

#endif /* CARD_READER_H_ */
