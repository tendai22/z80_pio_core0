//
// raw_service.h
// raw flash read/write service
//

#ifndef RAW_SERVICE_H
#define RAW_SERVICE_H

#include <stdbool.h>

//
// Core0 only.
//
// Initialize before launching Core1.
//
bool raw_service_init(void);

//
// Non-blocking service polling.
//
void raw_service_poll(void);

//
// True when the request handshake is idle.
//
// A RAW session may still be active.
//
bool raw_service_is_idle(void);

//
// True when a RAW session is active.
//
bool raw_service_has_session(void);

#endif // RAW_SERVICE_H
