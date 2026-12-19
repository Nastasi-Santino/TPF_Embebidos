/***************************************************************************//**
  @file     fmt.h
  @brief    Small printf-style formatter (iteration 6)
  @details  The console needs formatted text, but the printf family of the C
            library is large, may use the heap and is not reentrant in every
            library (newlib/Redlib), and it would bring floating point. This
            one is reentrant, uses only the caller's stack and supports what
            the console needs:
              %d %i %u %x %X %c %s %%   with flags '-' '0', width,
              precision for %s, and the 'l' length modifier (ignored: int and
              long are both 32 bits on the Cortex-M4).
            There is no floating point: fractional values are printed as
            integers ("12.34 %" = 1234 hundredths, see the console).
 ******************************************************************************/

#ifndef FMT_H_
#define FMT_H_

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief vsnprintf(): writes at most size-1 characters and a terminating 0.
 * @return Number of characters written (without the 0).
 */
int fmt_vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);

/**
 * @brief snprintf().
 */
int fmt_snprintf(char *buf, size_t size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

#endif /* FMT_H_ */
