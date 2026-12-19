/***************************************************************************//**
  @file     fmt.c
  @brief    Small printf-style formatter (iteration 6)
 ******************************************************************************/

#include "fmt.h"
#include <stdbool.h>

typedef struct
{
    char  *buf;
    size_t size;
    size_t len;         /**< Characters written so far (may exceed size-1: truncated) */
} out_t;

static void put(out_t *o, char c)
{
    if((o->len + 1U) < o->size)
    {
        o->buf[o->len] = c;
    }
    o->len++;
}

static void pad(out_t *o, char c, int n)
{
    while(n-- > 0)
    {
        put(o, c);
    }
}

/**
 * @brief Unsigned number in base 10 or 16, right/left aligned.
 */
static void number(out_t *o, uint32_t v, unsigned base, bool upper, bool negative,
                   int width, bool left, bool zero)
{
    char tmp[12];
    int  n = 0;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";

    do
    {
        tmp[n++] = digits[v % base];
        v /= base;
    } while(v != 0U);

    int total = n + (negative ? 1 : 0);

    if(!left && !zero)
    {
        pad(o, ' ', width - total);
    }
    if(negative)
    {
        put(o, '-');
    }
    if(!left && zero)
    {
        pad(o, '0', width - total);
    }
    while(n > 0)
    {
        put(o, tmp[--n]);
    }
    if(left)
    {
        pad(o, ' ', width - total);
    }
}

int fmt_vsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
    out_t o = { buf, size, 0U };

    if((buf == (char *)0) || (size == 0U))
    {
        return 0;
    }

    while(*fmt != '\0')
    {
        char c = *fmt++;

        if(c != '%')
        {
            put(&o, c);
            continue;
        }

        bool left = false;
        bool zero = false;
        int  width = 0;
        int  prec = -1;

        /* flags */
        while((*fmt == '-') || (*fmt == '0'))
        {
            if(*fmt == '-')
            {
                left = true;
            } else
            {
                zero = true;
            }
            fmt++;
        }
        /* width */
        if(*fmt == '*')
        {
            width = va_arg(ap, int);
            fmt++;
        } else
        {
            while((*fmt >= '0') && (*fmt <= '9'))
            {
                width = (width * 10) + (*fmt++ - '0');
            }
        }
        /* precision (strings) */
        if(*fmt == '.')
        {
            fmt++;
            prec = 0;
            if(*fmt == '*')
            {
                prec = va_arg(ap, int);
                fmt++;
            } else
            {
                while((*fmt >= '0') && (*fmt <= '9'))
                {
                    prec = (prec * 10) + (*fmt++ - '0');
                }
            }
        }
        /* length: int and long are both 32 bits */
        while(*fmt == 'l')
        {
            fmt++;
        }

        switch(*fmt++)
        {
            case 'd':
            case 'i':
            {
                int32_t  v = va_arg(ap, int32_t);
                uint32_t u = (v < 0) ? (uint32_t)(-(v + 1)) + 1U : (uint32_t)v;
                number(&o, u, 10U, false, v < 0, width, left, zero);
                break;
            }
            case 'u':
                number(&o, va_arg(ap, uint32_t), 10U, false, false, width, left, zero);
                break;
            case 'x':
                number(&o, va_arg(ap, uint32_t), 16U, false, false, width, left, zero);
                break;
            case 'X':
                number(&o, va_arg(ap, uint32_t), 16U, true, false, width, left, zero);
                break;
            case 'c':
                pad(&o, ' ', left ? 0 : width - 1);
                put(&o, (char)va_arg(ap, int));
                pad(&o, ' ', left ? width - 1 : 0);
                break;
            case 's':
            {
                const char *s = va_arg(ap, const char *);
                int n = 0;

                if(s == (const char *)0)
                {
                    s = "(null)";
                }
                while((s[n] != '\0') && ((prec < 0) || (n < prec)))
                {
                    n++;
                }
                if(!left)
                {
                    pad(&o, ' ', width - n);
                }
                for(int i = 0; i < n; i++)
                {
                    put(&o, s[i]);
                }
                if(left)
                {
                    pad(&o, ' ', width - n);
                }
                break;
            }
            case '%':
                put(&o, '%');
                break;
            default:
                put(&o, '?');
                break;
        }
    }

    o.buf[(o.len < o.size) ? o.len : (o.size - 1U)] = '\0';
    return (int)((o.len < o.size) ? o.len : (o.size - 1U));
}

int fmt_snprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    int     n;

    va_start(ap, fmt);
    n = fmt_vsnprintf(buf, size, fmt, ap);
    va_end(ap);

    return n;
}
