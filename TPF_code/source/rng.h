/***************************************************************************//**
  @file     rng.h
  @brief    RNGA: hardware random number generator of the K64
 ******************************************************************************/

#ifndef RNG_H_
#define RNG_H_

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief Clock gate and start (high assurance mode)
 * @return True if the RNGA reported no error
 */
bool rng_init(void);

/**
 * @brief Fills buf with random bytes (busy-waits ~10 us per word)
 * @return False if the RNGA reports a security violation or does not answer
 */
bool rng_read(void *buf, uint32_t length);

/**
 * @brief Mixes a value into the seed of the RNGA
 */
void rng_add_entropy(uint32_t value);

/**
 * @brief Start-up health test: words arrive, no error, no repeated word
 */
bool rng_selftest(void);

#endif /* RNG_H_ */
