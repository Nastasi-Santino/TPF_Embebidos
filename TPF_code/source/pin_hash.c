/***************************************************************************//**
  @file     pin_hash.c
  @brief    PINs stored as salted, stretched hashes (iteration 6)
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "pin_hash.h"
#include "sha256.h"
#include "rng.h"
#include "timestamp.h"
#include "hardware.h"
#include <string.h>

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static void hmac_keys(const uint8_t *key, uint32_t key_len, uint32_t inner[8], uint32_t outer[8]);
static void hmac_32(const uint32_t inner[8], const uint32_t outer[8], const uint8_t msg[32], uint8_t mac[32]);
static void state_to_bytes(const uint32_t s[8], uint8_t out[32]);

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

void hmac_sha256(const uint8_t *key, uint32_t key_len,
                 const uint8_t *msg, uint32_t msg_len, uint8_t mac[32])
{
    uint32_t     inner[8];
    uint32_t     outer[8];
    sha256_ctx_t ctx;
    uint8_t      ihash[32];

    hmac_keys(key, key_len, inner, outer);

    /* inner = H((K ^ ipad) || msg): the first block is already in `inner` */
    memcpy(ctx.h, inner, sizeof(inner));
    ctx.length = SHA256_BLOCK_SIZE;
    ctx.used   = 0U;
    sha256_update(&ctx, msg, msg_len);
    sha256_final(&ctx, ihash);

    /* outer = H((K ^ opad) || inner) */
    memcpy(ctx.h, outer, sizeof(outer));
    ctx.length = SHA256_BLOCK_SIZE;
    ctx.used   = 0U;
    sha256_update(&ctx, ihash, sizeof(ihash));
    sha256_final(&ctx, mac);
}

void pbkdf2_sha256(const uint8_t *password, uint32_t password_len,
                   const uint8_t *salt, uint32_t salt_len,
                   uint32_t iterations, uint8_t *key, uint32_t key_len)
{
    uint32_t inner[8];
    uint32_t outer[8];
    uint32_t block_index = 1U;

    if(iterations == 0U)
    {
        iterations = 1U;
    }

    /* The HMAC key (the password) is the same in every iteration: its two
     * padded blocks are compressed once */
    hmac_keys(password, password_len, inner, outer);

    while(key_len != 0U)
    {
        sha256_ctx_t ctx;
        uint8_t      u[32];
        uint8_t      t[32];
        uint8_t      be_index[4] = { (uint8_t)(block_index >> 24), (uint8_t)(block_index >> 16),
                                     (uint8_t)(block_index >> 8), (uint8_t)block_index };

        /* U1 = HMAC(P, S || INT(i)) */
        memcpy(ctx.h, inner, sizeof(inner));
        ctx.length = SHA256_BLOCK_SIZE;
        ctx.used   = 0U;
        sha256_update(&ctx, salt, salt_len);
        sha256_update(&ctx, be_index, sizeof(be_index));
        sha256_final(&ctx, u);
        memcpy(ctx.h, outer, sizeof(outer));
        ctx.length = SHA256_BLOCK_SIZE;
        ctx.used   = 0U;
        sha256_update(&ctx, u, sizeof(u));
        sha256_final(&ctx, u);
        memcpy(t, u, sizeof(t));

        /* Uj = HMAC(P, Uj-1), T = U1 ^ U2 ^ ... ^ Uc: two blocks per iteration */
        for(uint32_t j = 1U; j < iterations; j++)
        {
            hmac_32(inner, outer, u, u);
            for(uint32_t k = 0; k < 32U; k++)
            {
                t[k] ^= u[k];
            }
        }

        uint32_t n = (key_len < 32U) ? key_len : 32U;
        memcpy(key, t, n);
        key     += n;
        key_len -= n;
        block_index++;
    }
}

void pin_hash(const uint8_t *pin, uint8_t pin_len, const uint8_t id[PIN_ID_SIZE],
              const uint8_t salt[PIN_SALT_SIZE], uint32_t iterations, uint8_t hash[PIN_HASH_SIZE])
{
    uint8_t password[8];
    uint8_t s[PIN_SALT_SIZE + PIN_ID_SIZE];

    if(pin_len > sizeof(password))
    {
        pin_len = (uint8_t)sizeof(password);
    }
    /* The PIN as text ("10229"); the salt is the random part plus the ID
     * (text too), so a record copied to another user does not verify */
    for(uint8_t i = 0; i < pin_len; i++)
    {
        password[i] = (uint8_t)('0' + pin[i]);
    }
    memcpy(s, salt, PIN_SALT_SIZE);
    for(uint8_t i = 0; i < PIN_ID_SIZE; i++)
    {
        s[PIN_SALT_SIZE + i] = (uint8_t)('0' + id[i]);
    }

    pbkdf2_sha256(password, pin_len, s, sizeof(s), iterations, hash, PIN_HASH_SIZE);

    memset(password, 0, sizeof(password));     /* do not leave the PIN on the stack */
}

bool pin_verify(const uint8_t *pin, uint8_t pin_len, const uint8_t id[PIN_ID_SIZE],
                const uint8_t salt[PIN_SALT_SIZE], uint32_t iterations,
                const uint8_t hash[PIN_HASH_SIZE])
{
    uint8_t computed[PIN_HASH_SIZE];
    uint8_t diff = 0U;

    pin_hash(pin, pin_len, id, salt, iterations, computed);

    /* Constant time: always the 16 bytes, no early exit */
    for(uint32_t i = 0; i < PIN_HASH_SIZE; i++)
    {
        diff |= (uint8_t)(computed[i] ^ hash[i]);
    }
    memset(computed, 0, sizeof(computed));

    return diff == 0U;
}

bool pin_new_salt(uint8_t salt[PIN_SALT_SIZE])
{
    static uint32_t counter;
    uint8_t  digest[32];
    uint32_t seed[6];

    if(rng_read(salt, PIN_SALT_SIZE))
    {
        return true;
    }

    /* Fallback: unique per chip and per call, not unpredictable */
    seed[0] = SIM->UIDH;
    seed[1] = SIM->UIDMH;
    seed[2] = SIM->UIDML;
    seed[3] = SIM->UIDL;
    seed[4] = ++counter;
    seed[5] = ts_now();
    sha256(seed, sizeof(seed), digest);
    memcpy(salt, digest, PIN_SALT_SIZE);
    return false;
}

bool pin_hash_selftest(void)
{
    /* PBKDF2-HMAC-SHA256, P = "password", S = "salt", c = 2, dkLen = 32 */
    static const uint8_t expected[32] = {
        0xae, 0x4d, 0x0c, 0x95, 0xaf, 0x6b, 0x46, 0xd3, 0x2d, 0x0a, 0xdf, 0xf9, 0x28, 0xf0, 0x6d, 0xd0,
        0x2a, 0x30, 0x3f, 0x8e, 0xf3, 0xc2, 0x51, 0xdf, 0xd6, 0xe2, 0xd8, 0x5a, 0x95, 0x47, 0x4c, 0x43
    };
    uint8_t dk[32];

    pbkdf2_sha256((const uint8_t *)"password", 8U, (const uint8_t *)"salt", 4U, 2U, dk, sizeof(dk));
    return memcmp(dk, expected, sizeof(dk)) == 0;
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

/**
 * @brief SHA-256 states after the blocks K ^ ipad and K ^ opad.
 */
static void hmac_keys(const uint8_t *key, uint32_t key_len, uint32_t inner[8], uint32_t outer[8])
{
    uint8_t      k[SHA256_BLOCK_SIZE];
    uint8_t      block[SHA256_BLOCK_SIZE];
    sha256_ctx_t ctx;

    memset(k, 0, sizeof(k));
    if(key_len > SHA256_BLOCK_SIZE)
    {
        sha256(key, key_len, k);            /* long keys are hashed first */
    } else
    {
        memcpy(k, key, key_len);
    }

    sha256_init(&ctx);
    for(uint32_t i = 0; i < SHA256_BLOCK_SIZE; i++)
    {
        block[i] = (uint8_t)(k[i] ^ 0x36U);
    }
    memcpy(inner, ctx.h, 32U);
    sha256_compress(inner, block);

    for(uint32_t i = 0; i < SHA256_BLOCK_SIZE; i++)
    {
        block[i] = (uint8_t)(k[i] ^ 0x5cU);
    }
    memcpy(outer, ctx.h, 32U);
    sha256_compress(outer, block);

    memset(k, 0, sizeof(k));
    memset(block, 0, sizeof(block));
}

/**
 * @brief HMAC of a 32-byte message with precomputed key states: exactly two
 *        compressions (the message and its padding fit in one block).
 *        mac may be the same buffer as msg.
 */
static void hmac_32(const uint32_t inner[8], const uint32_t outer[8], const uint8_t msg[32], uint8_t mac[32])
{
    uint8_t  block[SHA256_BLOCK_SIZE];
    uint32_t s[8];

    /* Padding for 64 + 32 bytes = 768 bits = 0x300 */
    memset(&block[32], 0, 32U);
    block[32] = 0x80U;
    block[62] = 0x03U;
    block[63] = 0x00U;

    memcpy(block, msg, 32U);
    memcpy(s, inner, sizeof(s));
    sha256_compress(s, block);
    state_to_bytes(s, block);               /* inner hash -> message of the outer one */

    memcpy(s, outer, sizeof(s));
    sha256_compress(s, block);
    state_to_bytes(s, mac);
}

static void state_to_bytes(const uint32_t s[8], uint8_t out[32])
{
    for(uint32_t i = 0; i < 8U; i++)
    {
        out[4U * i]      = (uint8_t)(s[i] >> 24);
        out[4U * i + 1U] = (uint8_t)(s[i] >> 16);
        out[4U * i + 2U] = (uint8_t)(s[i] >> 8);
        out[4U * i + 3U] = (uint8_t)(s[i]);
    }
}
