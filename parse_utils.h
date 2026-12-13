//
// parse_utils.h
//

#ifndef PARSE_UTILS_H
#define PARSE_UTILS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

//
// Parse an ASCII decimal unsigned integer.
//
// The input need not be NUL-terminated.
// On failure, *value remains unchanged.
//
bool parse_decimal_u32(
    const char *text,
    size_t length,
    uint32_t *value);

#endif // PARSE_UTILS_H
