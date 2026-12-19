/***************************************************************************//**
  @file     post.h
  @brief    Power-on self-test (iteration 6)
  @details  Runs in main() before the RTOS starts, as the safety standards for
            appliances ask of their microcontrollers (IEC 60730 class B):

              RAM      March C- (non-destructive, block by block, interrupts
                       off) over the whole SRAM (256 KB) except the stack in
                       use: detects cells stuck at 0/1, transition faults and
                       coupling between cells.
              FLASH    CRC-32 of the program image with the CRC module,
                       compared with the value that tools/seal_image.py
                       wrote into the image after linking ("seal").
              CLOCK    The core clock (PLL, from the 50 MHz reference)
                       measured against the 1 kHz LPO, an independent
                       oscillator, with the LPTMR: a PLL that did not lock,
                       or a wrong divider, shows as a ratio far from 100000.
              WATCHDOG At power-on, blackbox.c lets the watchdog expire on
                       purpose and checks that it reset the MCU.
              CRYPTO   SHA-256 known answers (software and MMCAU) and PBKDF2.
              RNG      The RNGA delivers words, without errors or repetition.
              CRC      The CRC module itself, with its known answer.

            The results go to the console (command "arranque") and a failure
            is shown on the display at start-up. The system keeps working
            after a failure (POST_HALT_ON_FAIL 0): it is a TP and the board is
            the only one; a product would go to a safe state.
 ******************************************************************************/

#ifndef POST_H_
#define POST_H_

#include <stdint.h>
#include <stdbool.h>

/** 1: stop in a safe loop on a critical failure (RAM, flash, clock). */
#ifndef POST_HALT_ON_FAIL
#define POST_HALT_ON_FAIL   0
#endif

typedef enum
{
    POST_NOT_RUN = 0,
    POST_PASS,
    POST_FAIL,
    POST_WARN           /**< Not a failure, but not a full pass (e.g. image not sealed) */
} post_status_t;

typedef struct
{
    post_status_t ram;
    uint32_t      ram_bytes;        /**< Bytes tested */
    uint32_t      ram_us;
    uint32_t      ram_fail_addr;
    uint32_t      ram_fail_expected;
    uint32_t      ram_fail_read;

    post_status_t flash;
    bool          flash_sealed;     /**< seal_image.py wrote the seal */
    bool          flash_hw;         /**< Computed with the CRC module (else software) */
    uint32_t      flash_bytes;
    uint32_t      flash_crc;        /**< Computed */
    uint32_t      flash_expected;   /**< From the seal */
    uint32_t      flash_us;

    post_status_t clock;
    uint32_t      core_khz;         /**< Core clock if the LPO were exactly 1 kHz */
    uint32_t      lpo_mhz;          /**< LPO in mHz (1/1000 Hz) if the core were exact */

    post_status_t wdog;
    post_status_t crypto;
    bool          sha_sw;
    bool          sha_mmcau;
    bool          pbkdf2;
    post_status_t rng;
    post_status_t crc;              /**< CRC module known answer */
    uint32_t      total_us;
} post_result_t;

/**
 * @brief Runs every test (main(), after bb_boot() and ts_init()).
 */
void post_run(void);

const post_result_t *post_result(void);

/**
 * @brief true if a test that matters for safety failed (RAM, flash, clock, watchdog).
 */
bool post_failed(void);

/**
 * @brief Short name of the first failed test ("rAM", "FLASH"...), for the display.
 */
const char *post_first_failure(void);

#endif /* POST_H_ */
