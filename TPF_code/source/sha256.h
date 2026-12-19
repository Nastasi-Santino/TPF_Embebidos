/***************************************************************************//**
  @file     sha256.h
  @brief    SHA-256 (FIPS 180-4) in software and with the K64 MMCAU (iteration 6)
  @details  Two engines for the compression function (64 rounds over one
            64-byte block), selected at start-up by a known-answer test:

              - SOFTWARE: portable C, the reference.
              - MMCAU: the Memory-Mapped Cryptographic Acceleration Unit of
                the K64, a coprocessor on the private peripheral bus. It has
                nine 32-bit registers (CA0..CA8) and an accumulator (CAA);
                the CPU writes commands to its "direct" address (up to three
                per write) and loads/reads registers through "indirect"
                addresses. For SHA-256 the working variables a..h live in
                CA0..CA7, and each round is
                  CAA  = W[t] + K[t]
                  ADRA CA7 ; HASH HF2T ; HASH HF2C   T1 = h + S1(e) + Ch(e,f,g) + K + W
                  MVAR CA8 ; HASH HF2S ; HASH HF2M   CA8 = T1; CAA = T1 + S0(a) + Maj(a,b,c)
                  SHS2                               shift: h=g ... e=d+T1 ... a=T1+T2
                and the message schedule uses HF2U/HF2V (sigma0/sigma1).

            sha256_selftest() runs the FIPS 180-4 test vectors on both engines
            (as the FIPS 140 power-up known-answer tests do) and selects the
            MMCAU only if it gives the right digests; otherwise everything
            runs in software, with the same results.

            The MMCAU keeps state in its registers and the RTOS does not save
            them on a context switch: it is a shared resource. Each block is
            processed with the scheduler locked (~10-20 us, interrupts stay
            enabled), so two tasks can hash at the same time safely.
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
 * @brief One-shot hash.
 */
void sha256(const void *data, uint32_t length, uint8_t digest[SHA256_DIGEST_SIZE]);

/**
 * @brief Compression function of the selected engine (state += f(state, block)).
 */
void sha256_compress(uint32_t state[8], const uint8_t block[SHA256_BLOCK_SIZE]);

/**
 * @brief Known-answer tests of both engines; selects the MMCAU if it passes.
 * @return true if at least the software engine passed.
 */
bool sha256_selftest(void);

/**
 * @brief Engine in use, and the results of the self-test.
 */
sha_engine_t sha256_engine(void);
bool sha256_sw_ok(void);
bool sha256_mmcau_ok(void);

/**
 * @brief Selects an engine (benchmark). The MMCAU only if it passed its test.
 * @return The engine actually selected.
 */
sha_engine_t sha256_set_engine(sha_engine_t engine);

/**
 * @brief MMCAU status register (CASR: version in bits 31-28, IC/DPE errors).
 */
uint32_t sha256_mmcau_casr(void);

#endif /* SHA256_H_ */
