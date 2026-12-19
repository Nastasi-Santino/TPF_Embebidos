/***************************************************************************//**
  @file     rng.h
  @brief    RNGA: hardware random number generator of the K64 (iteration 6)
  @details  The RNGA produces 32-bit words from free-running ring oscillators
            whose jitter is the entropy source (true random, not a formula).
            Used for the salts of the PIN hashes (pin_hash.h): a salt must be
            unpredictable and different for every user, which a counter or
            the time cannot guarantee.
            Software can also add entropy (ER register): the time stamps of
            the card swipes are mixed in (rng_add_entropy()).
 ******************************************************************************/

#ifndef RNG_H_
#define RNG_H_

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief Clock gate and start (high assurance mode). Any context.
 * @return true if the RNGA reported no error.
 */
bool rng_init(void);

/**
 * @brief Fills buf with random bytes (busy-waits ~10 us per word).
 * @return false if the RNGA reports a security violation or does not answer.
 */
bool rng_read(void *buf, uint32_t length);

/**
 * @brief Mixes a value into the seed of the RNGA.
 */
void rng_add_entropy(uint32_t value);

/**
 * @brief Start-up health test: words arrive, no error, no repeated word.
 */
bool rng_selftest(void);

#endif /* RNG_H_ */
