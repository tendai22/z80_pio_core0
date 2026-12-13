//
// parse_utils.c
//

#include "parse_utils.h"

bool parse_decimal_u32(
    const char *text,
    size_t length,
    uint32_t *value)
{
    if (text == NULL ||
        length == 0u ||
        value == NULL) {

        return false;
    }

    uint32_t result = 0u;

    for (size_t i = 0; i < length; ++i) {

        char c = text[i];

        if (c < '0' || c > '9') {

            return false;
        }

        uint32_t digit =
            (uint32_t)(c - '0');

        //
        // Detect overflow before multiplication
        // and addition.
        //
        if (result > (UINT32_MAX - digit) / 10u) {

            return false;
        }

        result = result * 10u + digit;
    }

    //
    // Publish the result only on success.
    //
    *value = result;

    return true;
}
