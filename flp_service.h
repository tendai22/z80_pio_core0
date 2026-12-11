#ifndef FLP_SERVICE_H
#define FLP_SERVICE_H

#include <stdbool.h>

// Core0 only.
bool flp_service_init(void);
void flp_service_poll(void);
bool flp_service_is_idle(void);
bool flp_service_recover_poll(void);

#endif // FLP_SERVICE_H
