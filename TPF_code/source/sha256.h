/***************************************************************************//**
  @file     sha256.h
  @brief    SHA-256 (FIPS 180-4) in software and with the K64 MMCAU
 ******************************************************************************/

#ifndef SHA256_H_
#define SHA256_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define SHA256_DIGEST_SIZE  32U
#define SHA256_BLOCK_SIZE   64U

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

typedef enum
{
    SHA_ENGINE_SW = 0,
    SHA_ENGINE_MMCAU
} sha_engine_t;

typedef struct
{
    uint32_t h[8];                          /**< Chaining state */
    uint64_t length;                        /**< Bytes hashed so far */
    uint8_t  block[SHA256_BLOCK_SIZE];
    uint32_t used;                          /**< Bytes in block[] */
} sha256_ctx_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

void sha256_init(sha256_ctx_t *ctx);
void sha256_update(sha256_ctx_t *ctx, const void *data, uint32_t length);
void sha256_final(sha256_ctx_t *ctx, uint8_t digest[SHA256_DIGEST_SIZE]);

/**
 * @brief One-shot hash
 */
void sha256(const void *data, uint32_t length, uint8_t digest[SHA256_DIGEST_SIZE]);

/**
 * @brief Compression function of the selected engine (state += f(state, block))
 */
void sha256_compress(uint32_t state[8], const uint8_t block[SHA256_BLOCK_SIZE]);

/**
 * @brief Known-answer tests of both engines; selects the MMCAU if it passes
 * @return True if at least the software engine passed
 */
bool sha256_selftest(void);

/**
 * @brief Engine in use, and the results of the self-test
 */
sha_engine_t sha256_engine(void);
bool sha256_sw_ok(void);
bool sha256_mmcau_ok(void);

/**
 * @brief Selects an engine (benchmark)
 * @return The engine actually selected
 */
sha_engine_t sha256_set_engine(sha_engine_t engine);

/**
 * @brief MMCAU status register (CASR: version in bits 31-28, IC/DPE errors)
 */
uint32_t sha256_mmcau_casr(void);

#endif /* SHA256_H_ */
