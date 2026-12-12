//
// flash_owner.c
//
// Exclusive ownership of QMI flash services.
//

#include <stdatomic.h>

#include "flash_owner.h"

_Static_assert(ATOMIC_INT_LOCK_FREE == 2,
               "Flash owner requires lock-free atomic int");

static atomic_int current_owner =
    FLASH_OWNER_NONE;

static bool valid_owner(flash_owner_t owner)
{
    return owner == FLASH_OWNER_FLOPPY ||
           owner == FLASH_OWNER_RAW;
}

flash_owner_t flash_owner_get(void)
{
    return (flash_owner_t)atomic_load_explicit(
        &current_owner,
        memory_order_acquire);
}

bool flash_owner_try_acquire(flash_owner_t owner)
{
    if (!valid_owner(owner))
        return false;

    int expected = FLASH_OWNER_NONE;

    return atomic_compare_exchange_strong_explicit(
        &current_owner,
        &expected,
        (int)owner,
        memory_order_acq_rel,
        memory_order_acquire);
}

bool flash_owner_release(flash_owner_t owner)
{
    if (!valid_owner(owner))
        return false;

    int expected = (int)owner;

    return atomic_compare_exchange_strong_explicit(
        &current_owner,
        &expected,
        FLASH_OWNER_NONE,
        memory_order_acq_rel,
        memory_order_acquire);
}
