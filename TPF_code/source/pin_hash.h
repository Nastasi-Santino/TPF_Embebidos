/***************************************************************************//**
  @file     pin_hash.h
  @brief    PINs stored as salted, stretched hashes (iteration 6)
  @details  Up to iteration 5 the PIN of every user was in the flash in clear:
            anyone with a debugger (or the board) could read them all. Now
            the database keeps, for each user,
                salt = 16 random bytes (RNGA), different for every user
                hash = PBKDF2-HMAC-SHA256(PIN, salt || ID, c iterations), 16 bytes
            and the PIN never touches the flash. To check a PIN the same
            function is computed again and compared in constant time.

              - Salt: two users with the same PIN get different hashes, and a
                precomputed table ("rainbow table") is useless.
              - Iterations (key stretching, NIST SP 800-132 / RFC 8018):
                every guess costs c x 2 SHA-256 blocks. c is kept in the
                database, so it can change without invalidating old hashes.
              - Constant-time comparison: no early exit, so the time does not
                tell how many bytes matched.

            Honest limit: a 4-5 digit PIN has only 10^5 values; someone who
            copies the flash can still try them all offline. What really
            protects the PIN is the lockout after 3 wrong tries (online) and,
            in a product, the flash security bits (FSEC) that block reading
            the flash through the debugger.
 ******************************************************************************/

#ifndef PIN_HASH_H_
#define PIN_HASH_H_

#include <stdint.h>
#include <stdbool.h>

#define PIN_SALT_SIZE       16U
#define PIN_HASH_SIZE       16U
#define PIN_ID_SIZE         8U

/** Iterations for new hashes (the database stores the value it used) */
#ifndef PIN_KDF_ITERATIONS
#define PIN_KDF_ITERATIONS  1000U
#endif

/**
 * @brief PBKDF2-HMAC-SHA256 (RFC 8018), any lengths.
 */
void pbkdf2_sha256(const uint8_t *password, uint32_t password_len,
                   const uint8_t *salt, uint32_t salt_len,
                   uint32_t iterations, uint8_t *key, uint32_t key_len);

/**
 * @brief HMAC-SHA256 (RFC 2104).
 */
void hmac_sha256(const uint8_t *key, uint32_t key_len,
                 const uint8_t *msg, uint32_t msg_len, uint8_t mac[32]);

/**
 * @brief Hash of a PIN (digits 0..9) for the user with that ID.
 */
void pin_hash(const uint8_t *pin, uint8_t pin_len, const uint8_t id[PIN_ID_SIZE],
              const uint8_t salt[PIN_SALT_SIZE], uint32_t iterations, uint8_t hash[PIN_HASH_SIZE]);

/**
 * @brief true if the PIN matches the stored hash (constant-time comparison).
 */
bool pin_verify(const uint8_t *pin, uint8_t pin_len, const uint8_t id[PIN_ID_SIZE],
                const uint8_t salt[PIN_SALT_SIZE], uint32_t iterations,
                const uint8_t hash[PIN_HASH_SIZE]);

/**
 * @brief New random salt (RNGA). If the RNGA failed, a salt derived from the
 *        chip unique ID, a counter and a time stamp (unique, less random).
 * @return true if it came from the RNGA.
 */
bool pin_new_salt(uint8_t salt[PIN_SALT_SIZE]);

/**
 * @brief Known-answer test of HMAC/PBKDF2 (RFC 7914 / RFC 6070 style vectors).
 */
bool pin_hash_selftest(void);

#endif /* PIN_HASH_H_ */
