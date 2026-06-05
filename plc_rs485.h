/**
  ******************************************************************************
  * @file           : plc_rs485.h
  * @brief          : RS485 PLC backplane protocol interface.
  ******************************************************************************
  */
#ifndef PLC_RS485_H
#define PLC_RS485_H

#include "mx_hal_def.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PLC_RS485_MAX_PAYLOAD_SIZE 32U

typedef enum
{
  PLC_RS485_OK = 0,
  PLC_RS485_ERROR,
  PLC_RS485_TIMEOUT,
  PLC_RS485_BAD_ARGUMENT,
  PLC_RS485_BAD_FRAME,
  PLC_RS485_BAD_CRC,
  PLC_RS485_NO_UART
} plc_rs485_status_t;

typedef enum
{
  PLC_RS485_CMD_READ_INPUTS   = 0x01U,
  PLC_RS485_CMD_WRITE_OUTPUTS = 0x02U,
  PLC_RS485_CMD_GET_ID        = 0x03U
} plc_rs485_command_t;

plc_rs485_status_t plc_rs485_init(void);
void plc_rs485_deinit(void);

plc_rs485_status_t plc_rs485_exchange(uint8_t card_address,
                                      uint8_t command,
                                      const uint8_t *request_payload,
                                      uint8_t request_payload_len,
                                      uint8_t *response_payload,
                                      uint8_t response_payload_capacity,
                                      uint8_t *response_payload_len,
                                      uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* PLC_RS485_H */
