/***************************************************************************//**
  @file     card_reader.h
  @brief    Magnetic stripe card reader driver (RTOS)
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
 * @brief Configures pins, interrupts and the "swipe captured" semaphore
 * @return True on success
 */
bool card_reader_INIT(void);

/**
 * @brief Semaphore posted when a swipe has been captured (for OSPendMulti())
 */
OS_SEM *card_reader_Semaphore(void);

/**
 * @brief Decodes the captured swipe (Track 2) and releases the buffer
 * @param card Output structure
 * @return True if the frame passed the parity and LRC checks
 */
bool card_reader_Read(track2_card_t *card);

/**
 * @brief Releases the captured swipe without decoding it
 */
void card_reader_Discard(void);

/**
 * @brief a virtual swipe
 * @return False if a real swipe is in progress or not consumed yet
 */
bool card_reader_Inject(const uint8_t *pan, uint8_t pan_length);

/**
 * @brief True if the swipe waiting to be read came from card_reader_Inject()
 */
bool card_reader_WasInjected(void);

/**
 * @brief True if the swipe waiting to be read came from card_reader_Inject()
 */
bool card_reader_WasInjected(void);

/**
 * @brief Blocks until a swipe is captured or the timeout expires
 * @param timeout_ticks OS ticks (0 = forever)
 * @return True if a swipe is waiting to be read
 */
bool card_reader_Wait(OS_TICK timeout_ticks);

#endif /* CARD_READER_H_ */
