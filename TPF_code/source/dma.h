/***************************************************************************//**
  @file     dma.h
  @brief    eDMA + DMAMUX driver (K64F), uC/OS-III aware
  @author   Grupo 2 (TP3 driver adapted to the TPF)
 ******************************************************************************/

#ifndef DMA_H_
#define DMA_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdbool.h>
#include <stdint.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define DMA_CHANNEL_COUNT       16U

/* DMAMUX "always enabled" request slot (memory to memory, software paced) */
#define DMA_REQUEST_ALWAYS_ON   63U

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

typedef enum
{
    DMA_EVENT_MAJOR,    /**< Major loop completed */
    DMA_EVENT_HALF,     /**< Half of the major loop completed (half_irq) */
    DMA_EVENT_ERROR     /**< Configuration or bus error: the channel was stopped */
} DMA_event_t;

/* Called in interrupt context */
typedef void (*DMA_callback_t)(uint8_t channel, DMA_event_t event);

typedef struct
{
    uint8_t        request_source;      /**< DMAMUX source (e.g. FTM_dma_request_source()) */
    volatile const void *source;        /**< First source address */
    volatile void *destination;         /**< First destination address */
    uint8_t        transfer_size;       /**< Bytes per read and per write: 1, 2 or 4 */
    uint32_t       minor_bytes;         /**< Bytes moved per request (multiple of transfer_size) */
    int16_t        source_offset;       /**< Added to the source after each read */
    int16_t        destination_offset;  /**< Added to the destination after each write */
    uint8_t        source_modulo;       /**< 0: off. n: circular buffer of 2^n bytes */
    uint8_t        destination_modulo;  /**< 0: off. n: circular buffer of 2^n bytes */
    uint16_t       major_count;         /**< Requests per major loop (1..32767) */
    bool           one_shot;            /**< true: requests disabled at the end of the major loop (DREQ); restart with DMA_start() */
    bool           half_irq;            /**< true: also interrupt at half of the major loop */
    DMA_callback_t callback;            /**< NULL: no interrupts for this channel */
    uint8_t        irq_prio;            /**< NVIC priority of the channel interrupt (0..15) */
    bool           os_aware;            /**< true: the callback may call OS post services */
    bool           debug_tp;            /**< true: TP_DMA high while a one-shot transfer runs */
} DMA_channel_config_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Enables the eDMA/DMAMUX clocks and the error interrupt
 * @param error_irq_prio NVIC priority of the error interrupt
 * @return true if the eDMA is ready
 */
bool DMA_init(uint8_t error_irq_prio);

/**
 * @brief Configures a free channel
 * @return false if the channel is in use or an argument is invalid
 */
bool DMA_configure_channel(uint8_t channel, const DMA_channel_config_t *config);

/**
 * @brief Changes the buffers and/or length of a stopped channel
 * @param source NULL: keep the current one
 * @param destination NULL: keep the current one
 * @param major_count 0: keep the current one
 * @return false if the channel is running
 */
bool DMA_set_transfer(uint8_t channel, volatile const void *source,
                      volatile void *destination, uint16_t major_count);

/**
 * @brief Enables the hardware requests of the channel: the transfer starts with the next request
 */
bool DMA_start(uint8_t channel);

/**
 * @brief Disables the hardware requests (a minor loop in progress finishes)
 */
bool DMA_stop(uint8_t channel);

/**
 * @brief Current major loop count (requests left)
 */
uint16_t DMA_get_CITER(uint8_t channel);

/**
 * @brief Last value of the eDMA error status register (0: no error so far)
 */
uint32_t DMA_get_last_error(void);

#endif /* DMA_H_ */
