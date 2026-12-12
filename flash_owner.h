#ifndef FLASH_OWNER_H
#define FLASH_OWNER_H

#include <stdbool.h>

typedef enum {
    FLASH_OWNER_NONE = 0,
    FLASH_OWNER_FLOPPY,
    FLASH_OWNER_RAW
} flash_owner_t;

// Non-destructive owner inspection.
flash_owner_t flash_owner_get(void);

// Acquire ownership only from NONE.
bool flash_owner_try_acquire(flash_owner_t owner);

// Release only matching ownership.
bool flash_owner_release(flash_owner_t owner);

#endif
