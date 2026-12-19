/***************************************************************************//**
  @file     pin_hash.h
  @brief    PINs stored as salted, stretched hashes
 ******************************************************************************/

#ifndef PIN_HASH_H_
#define PIN_HASH_H_

#include <stdint.h>
#include <stdbool.h>

#define PIN_SALT_SIZE       16U
#define PIN_HASH_SIZE       16U
#define PIN_ID_SIZE         8U

/* PBKDF2 iterations for new hashes */
#ifndef PIN_KDF_ITERATIONS
#define PIN_KDF_ITERATIONS  1000U
#endif

/**
 * @brief PBKDF2-HMAC-SHA256 (RFC 8018), any lengths
 */
void pbkdf2_sha256(const uint8_t *password, uint32_t password_len,
                   const uint8_t *salt, uint32_t salt_len,
                   uint32_t iterations, uint8_t *key, uint32_t key_len);

/**
 * @brief HMAC-SHA256 (RFC 2104)
 */
void hmac_sha256(const uint8_t *key, uint32_t key_len,
                 const uint8_t *msg, uint32_t msg_len, uint8_t mac[32]);

/**
 * @brief Hash of a PIN (digits 0..9) for the user with that ID
 */
void pin_hash(const uint8_t *pin, uint8_t pin_len, const uint8_t id[PIN_ID_SIZE],
              const uint8_t salt[PIN_SALT_SIZE], uint32_t iterations, uint8_t hash[PIN_HASH_SIZE]);

/**
 * @brief True if the PIN matches the stored hash (constant-time comparison)
 */
bool pin_verify(const uint8_t *pin, uint8_t pin_len, const uint8_t id[PIN_ID_SIZE],
                const uint8_t salt[PIN_SALT_SIZE], uint32_t iterations,
                const uint8_t hash[PIN_HASH_SIZE]);

/**
 * @brief New random salt (RNGA)
 * @return True if it came from the RNGA
 */
bool pin_new_salt(uint8_t salt[PIN_SALT_SIZE]);

/**
 * @brief Known-answer test of HMAC/PBKDF2 (RFC 7914 / RFC 6070 style vectors)
 */
bool pin_hash_selftest(void);

#endif /* PIN_HASH_H_ */
