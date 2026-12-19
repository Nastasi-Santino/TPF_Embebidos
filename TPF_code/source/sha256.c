/***************************************************************************//**
  @file     sha256.c
  @brief    SHA-256 (FIPS 180-4) in software and with the K64 MMCAU (iteration 6)
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "sha256.h"
#include <string.h>
#include <os.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

/* ---- MMCAU programming model (K64 RM, chapter "MMCAU") ----------------------
 * Direct command register: up to three 9-bit commands per 32-bit write.
 * Indirect addresses: base + (command << 2) applies the command with the
 * written data (LDR, ADR) or returns a register (STR). */
#define MMCAU_DIRECT        (*(volatile uint32_t *)0xE0081000U)
#define MMCAU_INDIRECT(cmd) (*(volatile uint32_t *)(0xE0081800U + ((uint32_t)(cmd) << 2)))

/* Registers */
#define CAU_CASR    0U
#define CAU_CAA     1U
#define CAU_CA0     2U
#define CAU_CA7     9U
#define CAU_CA8     10U

/* Commands (opcode << 4 | register or function) */
#define CAU_LDR     0x010U      /**< Load register */
#define CAU_STR     0x020U      /**< Store (read) register */
#define CAU_ADR     0x030U      /**< Add to register */
#define CAU_ADRA    0x050U      /**< Add register to the accumulator */
#define CAU_MVAR    0x090U      /**< Move the accumulator to a register */
#define CAU_HASH    0x120U      /**< Hash function: CAA += f(...) */
#define CAU_SHS2    0x150U      /**< SHA-256 shift */

/* SHA-256 hash functions */
#define HF2C        6U          /**< Ch(e, f, g) = Ch(CA4, CA5, CA6) */
#define HF2M        7U          /**< Maj(a, b, c) = Maj(CA0, CA1, CA2) */
#define HF2S        8U          /**< Sigma0(a) */
#define HF2T        9U          /**< Sigma1(e) */
#define HF2U        10U         /**< sigma0(CA8) (message schedule) */
#define HF2V        11U         /**< sigma1(CA8) (message schedule) */

#define CAU_CMD1(c1)          (0x80000000U | ((uint32_t)(c1) << 22))
#define CAU_CMD3(c1, c2, c3)  (0x80100200U | ((uint32_t)(c1) << 22) | ((uint32_t)(c2) << 11) | (uint32_t)(c3))

#define CASR_IC     0x01U       /**< Illegal command */
#define CASR_DPE    0x02U       /**< DES parity error */

/* ---- SHA-256 functions -------------------------------------------------------- */
#define ROTR(x, n)  (((x) >> (n)) | ((x) << (32U - (n))))
#define CH(x, y, z) (((x) & (y)) ^ (~(x) & (z)))
#define MAJ(x,y,z)  (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define BSIG0(x)    (ROTR(x, 2U) ^ ROTR(x, 13U) ^ ROTR(x, 22U))
#define BSIG1(x)    (ROTR(x, 6U) ^ ROTR(x, 11U) ^ ROTR(x, 25U))
#define SSIG0(x)    (ROTR(x, 7U) ^ ROTR(x, 18U) ^ ((x) >> 3U))
#define SSIG1(x)    (ROTR(x, 17U) ^ ROTR(x, 19U) ^ ((x) >> 10U))

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static void compress_sw(uint32_t s[8], const uint8_t *p);
static void compress_mmcau(uint32_t s[8], const uint8_t *p);
static bool kat(void);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

static const uint32_t K[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
};

static const uint32_t IV[8] = {
    0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU, 0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U
};

static void (*compress)(uint32_t s[8], const uint8_t *p) = compress_sw;
static bool sw_ok;
static bool mmcau_ok;

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

void sha256_init(sha256_ctx_t *ctx)
{
    memcpy(ctx->h, IV, sizeof(IV));
    ctx->length = 0U;
    ctx->used   = 0U;
}

void sha256_update(sha256_ctx_t *ctx, const void *data, uint32_t length)
{
    const uint8_t *p = (const uint8_t *)data;

    ctx->length += length;

    while(length != 0U)
    {
        uint32_t n = SHA256_BLOCK_SIZE - ctx->used;

        if(n > length)
        {
            n = length;
        }
        memcpy(&ctx->block[ctx->used], p, n);
        ctx->used += n;
        p         += n;
        length    -= n;

        if(ctx->used == SHA256_BLOCK_SIZE)
        {
            sha256_compress(ctx->h, ctx->block);
            ctx->used = 0U;
        }
    }
}

void sha256_final(sha256_ctx_t *ctx, uint8_t digest[SHA256_DIGEST_SIZE])
{
    uint64_t bits = ctx->length * 8U;

    /* Padding: 0x80, zeros, and the length in bits (big endian) in the last 8 bytes */
    ctx->block[ctx->used++] = 0x80U;
    if(ctx->used > (SHA256_BLOCK_SIZE - 8U))
    {
        memset(&ctx->block[ctx->used], 0, SHA256_BLOCK_SIZE - ctx->used);
        sha256_compress(ctx->h, ctx->block);
        ctx->used = 0U;
    }
    memset(&ctx->block[ctx->used], 0, (SHA256_BLOCK_SIZE - 8U) - ctx->used);
    for(uint32_t i = 0; i < 8U; i++)
    {
        ctx->block[SHA256_BLOCK_SIZE - 1U - i] = (uint8_t)(bits >> (8U * i));
    }
    sha256_compress(ctx->h, ctx->block);

    for(uint32_t i = 0; i < 8U; i++)
    {
        digest[4U * i]      = (uint8_t)(ctx->h[i] >> 24);
        digest[4U * i + 1U] = (uint8_t)(ctx->h[i] >> 16);
        digest[4U * i + 2U] = (uint8_t)(ctx->h[i] >> 8);
        digest[4U * i + 3U] = (uint8_t)(ctx->h[i]);
    }
}

void sha256(const void *data, uint32_t length, uint8_t digest[SHA256_DIGEST_SIZE])
{
    sha256_ctx_t ctx;

    sha256_init(&ctx);
    sha256_update(&ctx, data, length);
    sha256_final(&ctx, digest);
}

void sha256_compress(uint32_t state[8], const uint8_t block[SHA256_BLOCK_SIZE])
{
    compress(state, block);
}

bool sha256_selftest(void)
{
    /* Software first: it is the reference */
    compress = compress_sw;
    sw_ok = kat();

    /* Then the MMCAU; kept only if it gives the same answers */
    compress = compress_mmcau;
    mmcau_ok = kat() && ((sha256_mmcau_casr() & (CASR_IC | CASR_DPE)) == 0U);

    compress = mmcau_ok ? compress_mmcau : compress_sw;
    return sw_ok;
}

sha_engine_t sha256_engine(void)
{
    return (compress == compress_mmcau) ? SHA_ENGINE_MMCAU : SHA_ENGINE_SW;
}

bool sha256_sw_ok(void)
{
    return sw_ok;
}

bool sha256_mmcau_ok(void)
{
    return mmcau_ok;
}

sha_engine_t sha256_set_engine(sha_engine_t engine)
{
    compress = ((engine == SHA_ENGINE_MMCAU) && mmcau_ok) ? compress_mmcau : compress_sw;
    return sha256_engine();
}

uint32_t sha256_mmcau_casr(void)
{
    return MMCAU_INDIRECT(CAU_STR + CAU_CASR);
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/**
 * @brief Reference compression function (FIPS 180-4, 6.2.2).
 */
static void compress_sw(uint32_t s[8], const uint8_t *p)
{
    uint32_t w[64];
    uint32_t a = s[0], b = s[1], c = s[2], d = s[3], e = s[4], f = s[5], g = s[6], h = s[7];

    for(uint32_t t = 0; t < 16U; t++)
    {
        w[t] = be32(&p[4U * t]);
    }
    for(uint32_t t = 16; t < 64U; t++)
    {
        w[t] = SSIG1(w[t - 2U]) + w[t - 7U] + SSIG0(w[t - 15U]) + w[t - 16U];
    }

    for(uint32_t t = 0; t < 64U; t++)
    {
        uint32_t t1 = h + BSIG1(e) + CH(e, f, g) + K[t] + w[t];
        uint32_t t2 = BSIG0(a) + MAJ(a, b, c);

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    s[0] += a; s[1] += b; s[2] += c; s[3] += d;
    s[4] += e; s[5] += f; s[6] += g; s[7] += h;
}

/**
 * @brief Compression function on the MMCAU (same algorithm, rounds in hardware).
 *        Runs with the scheduler locked: the coprocessor registers are not
 *        part of a task context.
 */
static void compress_mmcau(uint32_t s[8], const uint8_t *p)
{
    uint32_t w[64];
    OS_ERR   err;

    OSSchedLock(&err);                  /* OS_ERR_OS_NOT_RUNNING before OSStart(): fine */

    for(uint32_t r = 0; r < 8U; r++)
    {
        MMCAU_INDIRECT(CAU_LDR + CAU_CA0 + r) = s[r];   /* a..h -> CA0..CA7 */
    }

    for(uint32_t t = 0; t < 64U; t++)
    {
        if(t < 16U)
        {
            w[t] = be32(&p[4U * t]);
        } else
        {
            /* W[t] = sigma1(W[t-2]) + W[t-7] + sigma0(W[t-15]) + W[t-16] */
            MMCAU_INDIRECT(CAU_LDR + CAU_CAA) = w[t - 16U];
            MMCAU_INDIRECT(CAU_LDR + CAU_CA8) = w[t - 15U];
            MMCAU_DIRECT = CAU_CMD1(CAU_HASH + HF2U);
            MMCAU_INDIRECT(CAU_ADR + CAU_CAA) = w[t - 7U];
            MMCAU_INDIRECT(CAU_LDR + CAU_CA8) = w[t - 2U];
            MMCAU_DIRECT = CAU_CMD1(CAU_HASH + HF2V);
            w[t] = MMCAU_INDIRECT(CAU_STR + CAU_CAA);
        }

        MMCAU_INDIRECT(CAU_LDR + CAU_CAA) = w[t];
        MMCAU_INDIRECT(CAU_ADR + CAU_CAA) = K[t];
        MMCAU_DIRECT = CAU_CMD3(CAU_ADRA + CAU_CA7, CAU_HASH + HF2T, CAU_HASH + HF2C);
        MMCAU_DIRECT = CAU_CMD3(CAU_MVAR + CAU_CA8, CAU_HASH + HF2S, CAU_HASH + HF2M);
        MMCAU_DIRECT = CAU_CMD1(CAU_SHS2);
    }

    for(uint32_t r = 0; r < 8U; r++)
    {
        s[r] += MMCAU_INDIRECT(CAU_STR + CAU_CA0 + r);
    }

    OSSchedUnlock(&err);
}

/**
 * @brief FIPS 180-4 examples: "abc" (one block) and the 448-bit message (two
 *        blocks, the padding falls in a second block).
 */
static bool kat(void)
{
    static const uint8_t abc_digest[SHA256_DIGEST_SIZE] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad
    };
    static const uint8_t two_digest[SHA256_DIGEST_SIZE] = {
        0x24, 0x8d, 0x6a, 0x61, 0xd2, 0x06, 0x38, 0xb8, 0xe5, 0xc0, 0x26, 0x93, 0x0c, 0x3e, 0x60, 0x39,
        0xa3, 0x3c, 0xe4, 0x59, 0x64, 0xff, 0x21, 0x67, 0xf6, 0xec, 0xed, 0xd4, 0x19, 0xdb, 0x06, 0xc1
    };
    static const char two_msg[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    uint8_t d[SHA256_DIGEST_SIZE];

    sha256("abc", 3U, d);
    if(memcmp(d, abc_digest, sizeof(d)) != 0)
    {
        return false;
    }
    sha256(two_msg, (uint32_t)(sizeof(two_msg) - 1U), d);
    return memcmp(d, two_digest, sizeof(d)) == 0;
}
