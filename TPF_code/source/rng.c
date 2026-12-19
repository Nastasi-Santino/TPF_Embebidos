/***************************************************************************//**
  @file     rng.c
  @brief    RNGA: hardware random number generator of the K64 (iteration 6)
 ******************************************************************************/

#include "rng.h"
#include "hardware.h"
#include "timestamp.h"

#define RNG_WORD_TIMEOUT_US     2000U   /**< A word takes a few microseconds */

static bool started;

bool rng_init(void)
{
    /* The K64 header lists the RNGA clock gate in SCGC3 and in SCGC6: set both */
    SIM->SCGC3 |= SIM_SCGC3_RNGA_MASK;
    SIM->SCGC6 |= SIM_SCGC6_RNGA_MASK;

    RNG->CR = RNG_CR_INTM_MASK | RNG_CR_HA_MASK | RNG_CR_GO_MASK;  /* no interrupt, high assurance */
    started = true;

    return (RNG->SR & RNG_SR_SECV_MASK) == 0U;
}

static bool read_word(uint32_t *word)
{
    uint32_t t0 = ts_now();
    uint32_t limit = RNG_WORD_TIMEOUT_US * (ts_hz() / 1000000U);

    while((RNG->SR & RNG_SR_OREG_LVL_MASK) == 0U)
    {
        if(((RNG->SR & RNG_SR_SECV_MASK) != 0U) || ((uint32_t)(ts_now() - t0) > limit))
        {
            return false;
        }
    }
    *word = RNG->OR;
    return (RNG->SR & RNG_SR_SECV_MASK) == 0U;
}

bool rng_read(void *buf, uint32_t length)
{
    uint8_t *p = (uint8_t *)buf;

    if(!started && !rng_init())
    {
        return false;
    }

    while(length != 0U)
    {
        uint32_t w;

        if(!read_word(&w))
        {
            return false;
        }
        for(uint32_t i = 0; (i < 4U) && (length != 0U); i++)
        {
            *p++ = (uint8_t)(w >> (8U * i));
            length--;
        }
    }
    return true;
}

void rng_add_entropy(uint32_t value)
{
    if(started)
    {
        RNG->ER = value;
    }
}

bool rng_selftest(void)
{
    uint32_t w[4];

    if(!rng_read(w, sizeof(w)))
    {
        return false;
    }
    /* A stuck generator repeats itself; 4 different words is the minimum to ask */
    for(uint32_t i = 0; i < 4U; i++)
    {
        for(uint32_t j = i + 1U; j < 4U; j++)
        {
            if(w[i] == w[j])
            {
                return false;
            }
        }
    }
    return true;
}
