/***************************************************************************//**
  @file     post.c
  @brief    Power-on self-test (iteration 6)
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "post.h"
#include "crc32.h"
#include "sha256.h"
#include "pin_hash.h"
#include "rng.h"
#include "blackbox.h"
#include "timestamp.h"
#include "hardware.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

/* SRAM_L (64 KB) + SRAM_U (192 KB), contiguous */
#define RAM_START           0x1FFF0000U
#define RAM_END             0x20030000U
#define RAM_BLOCK_WORDS     16U             /**< 64 bytes per block, interrupts off meanwhile */
#define STACK_GUARD         2048U           /**< Bytes around the current SP that are not tested */

/* Clock test: N LPO periods (1 ms each) */
#define CLOCK_LPO_PERIODS   20U
#define CLOCK_MIN_PERMILLE  600U            /**< Accepted ratio: 0.6 .. 1.6 of the nominal one */
#define CLOCK_MAX_PERMILLE  1600U           /**< (the LPO is not trimmed) */
#define CLOCK_TIMEOUT_MS    200U

#define SEAL_MAGIC0         0x4C414553U     /**< "SEAL" */
#define SEAL_MAGIC1         0x32475054U     /**< "TPG2" */
#define SEAL_UNSEALED       0xFFFFFFFFU

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/**
 * @brief Written into the image by tools/seal_image.py after linking.
 *        CRC-32 of the flash from address 0 up to `length`, without these
 *        16 bytes. volatile: the compiler must read the flash, not fold the
 *        initial values.
 */
typedef struct
{
    uint32_t magic[2];
    uint32_t length;
    uint32_t crc;
} image_seal_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static void test_ram(void);
static bool march_block(volatile uint32_t *p) __attribute__((noinline));
static void test_flash(void);
static void test_clock(void);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

__attribute__((used, aligned(4)))
const volatile image_seal_t image_seal = { { SEAL_MAGIC0, SEAL_MAGIC1 }, SEAL_UNSEALED, SEAL_UNSEALED };

static post_result_t res;

/* The image starts at address 0. Not a constant: for the compiler a pointer
 * equal to NULL is "never dereferenced" (it may replace the access by a trap
 * at -O2); for the Cortex-M4, address 0 is the vector table. */
static volatile uint32_t image_start = 0U;

/* First failing cell of the RAM test */
static uint32_t fail_addr;
static uint32_t fail_expected;
static uint32_t fail_read;

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

void post_run(void)
{
    uint32_t t0 = ts_now();
    const bb_info_t *bb = bb_info();

    /* Cycle counter for the clock test */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL        |= DWT_CTRL_CYCCNTENA_Msk;

    test_ram();

    res.crc = crc32_hw_init() ? POST_PASS : POST_FAIL;
    test_flash();

    test_clock();

    /* The watchdog test ran in bb_boot() (power-on only) */
    if(bb->wdog_tested)
    {
        res.wdog = bb->wdog_test_ok ? POST_PASS : POST_FAIL;
    } else
    {
        res.wdog = POST_NOT_RUN;
    }

    res.sha_sw    = sha256_selftest();
    res.sha_mmcau = sha256_mmcau_ok();
    res.pbkdf2    = pin_hash_selftest();
    if(res.sha_sw && res.pbkdf2)
    {
        res.crypto = res.sha_mmcau ? POST_PASS : POST_WARN;     /* works, without the accelerator */
    } else
    {
        res.crypto = POST_FAIL;
    }

    res.rng = (rng_init() && rng_selftest()) ? POST_PASS : POST_FAIL;

    res.total_us = ts_to_us(ts_now() - t0);

#if POST_HALT_ON_FAIL
    if(post_failed())
    {
        while(1)
        {
            /* safe state: nothing runs, the latch stays closed */
        }
    }
#endif
}

const post_result_t *post_result(void)
{
    return &res;
}

bool post_failed(void)
{
    return (res.ram == POST_FAIL) || (res.flash == POST_FAIL) || (res.clock == POST_FAIL) ||
           (res.wdog == POST_FAIL) || (res.crypto == POST_FAIL);
}

const char *post_first_failure(void)
{
    if(res.ram == POST_FAIL)    { return "RAM";      }
    if(res.flash == POST_FAIL)  { return "FLASH";    }
    if(res.clock == POST_FAIL)  { return "RELOJ";    }
    if(res.wdog == POST_FAIL)   { return "WATCHDOG"; }
    if(res.crypto == POST_FAIL) { return "CRIPTO";   }
    if(res.rng == POST_FAIL)    { return "RNG";      }
    if(res.crc == POST_FAIL)    { return "CRC";      }
    return "";
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

/**
 * @brief Whole SRAM, 64 bytes at a time. The block is copied to the stack,
 *        tested and restored with interrupts disabled, so the program (its
 *        variables, the black box) does not notice. The stack in use is
 *        skipped: the copy and the loop variables live there.
 */
static void test_ram(void)
{
    uint32_t t0 = ts_now();
    uint32_t sp = __get_MSP();
    uint32_t skip_lo = (sp > STACK_GUARD) ? ((sp - STACK_GUARD) & ~63U) : 0U;
    uint32_t skip_hi = (sp + STACK_GUARD + 63U) & ~63U;
    uint32_t tested  = 0U;
    bool     ok      = true;

    for(uint32_t a = RAM_START; ok && (a < RAM_END); a += 4U * RAM_BLOCK_WORDS)
    {
        if((a >= skip_lo) && (a < skip_hi))
        {
            continue;
        }

        uint32_t primask = __get_PRIMASK();
        __disable_irq();
        ok = march_block((volatile uint32_t *)a);
        __set_PRIMASK(primask);

        tested += 4U * RAM_BLOCK_WORDS;
    }

    res.ram_bytes = tested;
    res.ram_us    = ts_to_us(ts_now() - t0);
    res.ram       = ok ? POST_PASS : POST_FAIL;
    if(!ok)
    {
        res.ram_fail_addr     = fail_addr;
        res.ram_fail_expected = fail_expected;
        res.ram_fail_read     = fail_read;
    }
}

/**
 * @brief Expected value check of the March test.
 */
static bool check(volatile uint32_t *cell, uint32_t expected)
{
    uint32_t v = *cell;

    if(v != expected)
    {
        fail_addr     = (uint32_t)cell;
        fail_expected = expected;
        fail_read     = v;
        return false;
    }
    return true;
}

/**
 * @brief March C- with two backgrounds (all zeros and 0x55555555, which also
 *        exercises neighbouring bits of the same word):
 *          up(w0) up(r0,w1) up(r1,w0) down(r0,w1) down(r1,w0) up(r0)
 */
static bool march_block(volatile uint32_t *p)
{
    static const uint32_t background[2] = { 0x00000000U, 0x55555555U };
    uint32_t save[RAM_BLOCK_WORDS];
    bool     ok = true;

    for(uint32_t i = 0; i < RAM_BLOCK_WORDS; i++)
    {
        save[i] = p[i];
    }

    for(uint32_t b = 0; ok && (b < 2U); b++)
    {
        uint32_t zero = background[b];
        uint32_t one  = ~zero;
        uint32_t i;

        for(i = 0; i < RAM_BLOCK_WORDS; i++)
        {
            p[i] = zero;
        }
        for(i = 0; ok && (i < RAM_BLOCK_WORDS); i++)
        {
            ok = check(&p[i], zero);
            p[i] = one;
        }
        for(i = 0; ok && (i < RAM_BLOCK_WORDS); i++)
        {
            ok = check(&p[i], one);
            p[i] = zero;
        }
        for(i = RAM_BLOCK_WORDS; ok && (i-- > 0U); )
        {
            ok = check(&p[i], zero);
            p[i] = one;
        }
        for(i = RAM_BLOCK_WORDS; ok && (i-- > 0U); )
        {
            ok = check(&p[i], one);
            p[i] = zero;
        }
        for(i = 0; ok && (i < RAM_BLOCK_WORDS); i++)
        {
            ok = check(&p[i], zero);
        }
    }

    for(uint32_t i = 0; i < RAM_BLOCK_WORDS; i++)
    {
        p[i] = save[i];
    }

    return ok;
}

/**
 * @brief CRC-32 of the image, without the seal itself.
 */
static void test_flash(void)
{
    uint32_t t0     = ts_now();
    uint32_t seal   = (uint32_t)&image_seal;
    uint32_t length = image_seal.length;
    uint32_t crc;

    res.flash_sealed = (image_seal.magic[0] == SEAL_MAGIC0) && (image_seal.magic[1] == SEAL_MAGIC1) &&
                       (length != SEAL_UNSEALED) && (length > seal + sizeof(image_seal_t)) &&
                       (length <= 0x100000U);
    if(!res.flash_sealed)
    {
        /* Not sealed: compute up to the seal, so the value is still useful */
        length = seal + sizeof(image_seal_t);
    }

    res.flash_hw = (res.crc == POST_PASS);
    if(res.flash_hw)
    {
        crc32_hw_start();
        crc32_hw_update((const void *)image_start, seal - image_start);
        crc32_hw_update((const void *)(seal + sizeof(image_seal_t)), length - (seal + sizeof(image_seal_t)));
        crc = crc32_hw_result();
    } else
    {
        crc = crc32_sw(0U, (const void *)image_start, seal - image_start);
        crc = crc32_sw(crc, (const void *)(seal + sizeof(image_seal_t)), length - (seal + sizeof(image_seal_t)));
    }

    res.flash_bytes    = length - (uint32_t)sizeof(image_seal_t);
    res.flash_crc      = crc;
    res.flash_expected = image_seal.crc;
    res.flash_us       = ts_to_us(ts_now() - t0);

    if(!res.flash_sealed)
    {
        res.flash = POST_WARN;
    } else
    {
        res.flash = (crc == image_seal.crc) ? POST_PASS : POST_FAIL;
    }
}

/**
 * @brief Waits for the LPTMR compare flag; false on time-out.
 */
static bool wait_tcf(void)
{
    uint32_t start = DWT->CYCCNT;
    uint32_t limit = (SystemCoreClock / 1000U) * CLOCK_TIMEOUT_MS;

    while((LPTMR0->CSR & LPTMR_CSR_TCF_MASK) == 0U)
    {
        if((DWT->CYCCNT - start) > limit)
        {
            return false;
        }
    }
    return true;
}

/**
 * @brief Core cycles in CLOCK_LPO_PERIODS periods of the LPO. The first
 *        compare synchronizes with an LPO edge; the second one closes an
 *        exact number of periods.
 */
static void test_clock(void)
{
    uint32_t c0;
    uint32_t c1;
    uint32_t cycles;
    uint32_t nominal = (SystemCoreClock / 1000U) * CLOCK_LPO_PERIODS;

    SIM->SCGC5 |= SIM_SCGC5_LPTMR_MASK;

    LPTMR0->CSR = 0U;                                           /* off, time counter mode */
    LPTMR0->PSR = LPTMR_PSR_PCS(1U) | LPTMR_PSR_PBYP_MASK;      /* LPO 1 kHz, no prescaler */
    LPTMR0->CMR = CLOCK_LPO_PERIODS - 1U;
    LPTMR0->CSR = LPTMR_CSR_TEN_MASK;

    if(!wait_tcf())
    {
        res.clock = POST_FAIL;                                  /* the LPO does not run */
        LPTMR0->CSR = 0U;
        return;
    }
    LPTMR0->CSR = LPTMR_CSR_TEN_MASK | LPTMR_CSR_TCF_MASK;      /* w1c, keeps it running */
    c0 = DWT->CYCCNT;
    if(!wait_tcf())
    {
        res.clock = POST_FAIL;
        LPTMR0->CSR = 0U;
        return;
    }
    c1 = DWT->CYCCNT;
    LPTMR0->CSR = 0U;

    cycles = c1 - c0;
    res.core_khz = cycles / CLOCK_LPO_PERIODS;                  /* cycles per LPO period = kHz */
    res.lpo_mhz  = (uint32_t)(((uint64_t)SystemCoreClock * CLOCK_LPO_PERIODS * 1000U) / (cycles ? cycles : 1U));

    uint32_t permille = (uint32_t)(((uint64_t)cycles * 1000U) / nominal);
    res.clock = ((permille >= CLOCK_MIN_PERMILLE) && (permille <= CLOCK_MAX_PERMILLE)) ? POST_PASS : POST_FAIL;
}
