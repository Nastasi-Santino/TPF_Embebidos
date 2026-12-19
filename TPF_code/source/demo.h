/***************************************************************************//**
  @file     demo.h
  @brief    Demo mode: a scripted sequence of virtual users
 ******************************************************************************/

#ifndef DEMO_H_
#define DEMO_H_

#include <stdint.h>
#include <stdbool.h>

/* One input of the script */
typedef enum
{
    DEMO_ACT_NONE = 0,
    DEMO_ACT_RIGHT,         /**< Encoder one detent clockwise */
    DEMO_ACT_LEFT,          /**< Encoder one detent counter-clockwise */
    DEMO_ACT_PRESS,         /**< Encoder button */
    DEMO_ACT_SWIPE,         /**< Virtual card: pan/pan_length */
    DEMO_ACT_TEXT,          /**< Scrolling message: text */
    DEMO_ACT_END            /**< End of the demo */
} demo_act_kind_t;

typedef struct
{
    demo_act_kind_t kind;
    uint8_t         pan[16];
    uint8_t         pan_length;
    const char     *text;
    uint32_t        delay_ms;   /**< Wait after this input before the next one */
} demo_act_t;

/* A user of the demo database */
typedef struct
{
    uint8_t     id[8];
    const char *pin;
    uint8_t     floor;
    bool        inside;         /**< Already inside when the demo starts */
} demo_user_t;

/**
 * @brief Restarts the script from the beginning
 */
void demo_rewind(void);

/**
 * @brief Next input of the script
 * @return False when the script ended
 */
bool demo_next(demo_act_t *act);

/**
 * @brief Users of the demo database (index 0 is a placeholder administrator)
 */
const demo_user_t *demo_users(uint8_t *count);

#endif /* DEMO_H_ */
