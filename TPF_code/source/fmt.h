/***************************************************************************//**
  @file     fmt.h
  @brief    Small printf-style formatter
 ******************************************************************************/

#ifndef FMT_H_
#define FMT_H_

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief vsnprintf(): writes at most size-1 characters and a terminating 0
 * @return Number of characters written (without the 0)
 */
int fmt_vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);

/**
 * @brief snprintf()
 */
int fmt_snprintf(char *buf, size_t size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

#endif /* FMT_H_ */
