/***************************************************************************//**
  @file     App.h
  @brief    Access control application (main thread)
 ******************************************************************************/

#ifndef APP_H_
#define APP_H_

#include <stdbool.h>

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

#endif /* APP_H_ */
