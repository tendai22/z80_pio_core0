//
// cpm_system.h: CP/M system startup interface
//

#ifndef CPM_SYSTEM_H
#define CPM_SYSTEM_H

//
// Initialize the CP/M system and run the Core0 service loop.
//
// This entry point is shared by the production build and
// MODE 26 so that both configurations use the same startup
// sequence and runtime service implementation.
//
// Core1 is launched only after all required services have
// been initialized and their initial states validated.
//
// This function does not return during normal operation
// or after a fatal startup error.
//

int cpm_system_main(void);

#endif // CPM_SYSTEM_H
