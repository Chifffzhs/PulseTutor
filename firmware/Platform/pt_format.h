#ifndef PT_FORMAT_H
#define PT_FORMAT_H

#include <stddef.h>

/* Bounded integer formatting for PulseTutor's fixed UART records. */
void pt_format(char *out, size_t capacity, const char *format, ...)
    __attribute__((format(printf, 3, 4)));

#endif
