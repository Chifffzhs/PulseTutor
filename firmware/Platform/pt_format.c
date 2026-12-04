#include "pt_format.h"

#include <stdbool.h>
#include <stdarg.h>

void pt_format(char *out, size_t capacity, const char *format, ...)
{
    if (capacity == 0U) {
        return;
    }
    char *const end = out + capacity - 1U;
    va_list args;
    va_start(args, format);
    while (*format && out < end) {
        if (*format != '%') {
            *out++ = *format++;
            continue;
        }
        ++format;
        bool wide = format[0] == '0' && format[1] == '2';
        if (wide) {
            format += 2;
        }
        bool long_value = *format == 'l';
        if (long_value) {
            ++format;
        }
        switch (*format) {
        case 's': {
            const char *arg = va_arg(args, const char *);
            while (*arg && out < end) {
                *out++ = *arg++;
            }
            break;
        }
        case 'd':
        case 'u':
        case 'x': {
            unsigned long value;
            if (*format == 'd') {
                long arg = long_value ? va_arg(args, long) : va_arg(args, int);
                value = (unsigned long)arg;
                if (arg < 0) {
                    *out++ = '-';
                    value = 0UL - value;
                }
            } else {
                value = long_value ? va_arg(args, unsigned long) : va_arg(args, unsigned);
            }
            unsigned base = *format == 'x' ? 16U : 10U;
            char reversed[3 * sizeof(unsigned long)];
            unsigned length = 0;
            do {
                reversed[length++] = "0123456789abcdef"[value % base];
                value /= base;
            } while (value);
            if (wide && length == 1U) {
                reversed[length++] = '0';
            }
            while (length && out < end) {
                *out++ = reversed[--length];
            }
            break;
        }
        case '\0':
            *out = '\0';
            va_end(args);
            return;
        default:
            *out++ = *format;
            break;
        }
        ++format;
    }
    va_end(args);
    *out = '\0';
}
