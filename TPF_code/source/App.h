/***************************************************************************//**
  @file     App.h
  @brief    Access control application (main thread)
 ******************************************************************************/

#ifndef APP_H_
#define APP_H_

#include <stdbool.h>
#include <stdint.h>

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/**
 * @brief Requests to the application thread (iteration 6). They travel in the
 *        encoder event queue, after the encoder codes, so the thread wakes up
 *        exactly as with a rotation.
 */
typedef enum
{
    APP_REQ_DEMO = 0x10,    /**< SW2 / console "demo": start or stop the demo */
    APP_REQ_REST,           /**< SW3 / console "reposo": rest mode now (or wake up) */
    APP_REQ_HANG            /**< Console "falla colgar": infinite loop (watchdog demo) */
} app_request_t;

/** State of the application, for the console */
typedef struct
{
    uint8_t  users;                 /**< Regular users (administrator excluded) */
    uint8_t  occupancy[3];          /**< Persons per floor */
    uint8_t  brightness;            /**< Matrix brightness level */
    uint8_t  color_mode;
    uint16_t kdf_iter;              /**< PBKDF2 iterations of the stored hashes */
    bool     resting;               /**< Rest mode (display off) */
    bool     demo;                  /**< Demo mode running */
    bool     admin;                 /**< Administrator session open on the device */
} app_status_t;

/** One user, for the console (never the PIN: it is not stored anywhere) */
typedef struct
{
    uint8_t id[8];
    uint8_t floor;
    bool    inside;
    bool    blocked;
    uint8_t fails;
    uint8_t salt[16];
    uint8_t hash[16];
} app_user_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Initializes the drivers used by the application and loads the users,
 *        the settings and the occupancy from flash (it sends them to Vis).
 * @note  Called once from the start task (OS already running), before the
 *        application thread is created.
 * @return true if every driver initialized correctly.
 */
bool App_Init(void);

/**
 * @brief Application thread body (pass it to OSTaskCreate()).
 * @details Event-driven version of the TP1 state machine: the thread blocks in
 *          OSPendMulti() on the encoder queue and the card reader semaphore,
 *          with a timeout equal to the time left in the current state.
 */
void App_Task(void *p_arg);

/**
 * @brief Posts a request to the application thread (any task or ISR; never blocks).
 */
bool App_Request(app_request_t request);

/**
 * @brief Copy of the state (console).
 */
void App_GetStatus(app_status_t *status);

/**
 * @brief Copy of one user, 0 = administrator (console).
 * @return false if the index is not in use.
 */
bool App_GetUser(uint8_t index, app_user_t *user);

/**
 * @brief Checks the administrator PIN (console login), with the same PBKDF2
 *        verification as the keypad.
 */
bool App_CheckAdminPin(const uint8_t *digits, uint8_t length);

#endif /* APP_H_ */
