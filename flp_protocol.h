//
// flp_protocol.h
//
// Common protocol definitions for virtual floppy services.
//

#ifndef FLP_PROTOCOL_H
#define FLP_PROTOCOL_H

//
// FLP_COMMAND values
//

#define FLP_CMD_READ       1u
#define FLP_CMD_WRITE      2u

//
// FLP_ERROR values
//

#define FLP_ERR_OK         0u
#define FLP_ERR_COMMAND    1u
#define FLP_ERR_DRIVE      2u
#define FLP_ERR_CHS        3u
#define FLP_ERR_BUFFER     4u
#define FLP_ERR_READ       5u
#define FLP_ERR_WRITE      6u
#define FLP_ERR_TIMEOUT    7u
#define FLP_ERR_INTERNAL   8u
#define FLP_ERR_BUSY       9u

#endif // FLP_PROTOCOL_H
