//
// cdc_console.h
//
// Core0-side USB CDC console service.
//

#ifndef CDC_CONSOLE_H
#define CDC_CONSOLE_H

void cdc_send_poll(void);
void cdc_receive_poll(void);

void cdc_wait_connected(void);

#endif // CDC_CONSOLE_H
