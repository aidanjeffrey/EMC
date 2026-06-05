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

#define PLC_RS485_CHANNEL_COUNT 8U
#define PLC_RS485_ANALOG_MAX_14BIT 0x3FFFU
#define PLC_RS485_MAX_PAYLOAD_SIZE 32U

#define PLC_RS485_DI_PAYLOAD_SIZE 1U
#define PLC_RS485_DO_PAYLOAD_SIZE 1U
#define PLC_RS485_AI_PAYLOAD_SIZE (PLC_RS485_CHANNEL_COUNT * 2U)
#define PLC_RS485_AO_PAYLOAD_SIZE (PLC_RS485_CHANNEL_COUNT * 2U)

#define PLC_RS485_CAP_DI 0x01U
#define PLC_RS485_CAP_DO 0x02U
#define PLC_RS485_CAP_AI 0x04U
#define PLC_RS485_CAP_AO 0x08U

#define PLC_RS485_PROTOCOL_VERSION 1U

typedef enum
{
  PLC_RS485_OK = 0,
  PLC_RS485_ERROR,
  PLC_RS485_TIMEOUT,
  PLC_RS485_BAD_ARGUMENT,
  PLC_RS485_BAD_FRAME,
  PLC_RS485_BAD_CRC,
  PLC_RS485_NO_UART,
  PLC_RS485_UNEXPECTED_RESPONSE
} plc_rs485_status_t;

typedef enum
{
  PLC_RS485_CMD_GET_ID         = 0x01U,
  PLC_RS485_CMD_READ_DI        = 0x10U,
  PLC_RS485_CMD_WRITE_DO       = 0x11U,
  PLC_RS485_CMD_READ_AI        = 0x12U,
  PLC_RS485_CMD_WRITE_AO       = 0x13U,
  PLC_RS485_CMD_READ_INPUTS    = PLC_RS485_CMD_READ_DI,
  PLC_RS485_CMD_WRITE_OUTPUTS  = PLC_RS485_CMD_WRITE_DO
} plc_rs485_command_t;

typedef enum
{
  PLC_RS485_CARD_TYPE_UNKNOWN = 0x00U,
  PLC_RS485_CARD_TYPE_DI      = 0x01U,
  PLC_RS485_CARD_TYPE_DO      = 0x02U,
  PLC_RS485_CARD_TYPE_AI      = 0x03U,
  PLC_RS485_CARD_TYPE_AO      = 0x04U
} plc_rs485_card_type_t;

typedef struct
{
  uint8_t protocol_version;
  uint8_t card_type;
  uint8_t firmware_major;
  uint8_t firmware_minor;
  uint8_t hardware_revision;
  uint8_t channel_count;
  uint8_t capability_flags;
  uint8_t input_payload_size;
  uint8_t output_payload_size;
  uint8_t analog_resolution_bits;
} plc_rs485_card_identity_t;

typedef struct
{
  uint8_t bits;
} plc_rs485_di_image_t;

typedef struct
{
  uint8_t bits;
} plc_rs485_do_image_t;

typedef struct
{
  uint16_t channel[PLC_RS485_CHANNEL_COUNT];
} plc_rs485_ai_image_t;

typedef struct
{
  uint16_t channel[PLC_RS485_CHANNEL_COUNT];
} plc_rs485_ao_image_t;

typedef struct
{
  uint32_t tx_frames;
  uint32_t rx_frames;
  uint32_t successful_exchanges;
  uint32_t timeout_errors;
  uint32_t no_response_errors;
  uint32_t bad_frame_errors;
  uint32_t bad_crc_errors;
  uint32_t unexpected_response_errors;
  uint32_t uart_errors;
  uint32_t argument_errors;
  plc_rs485_status_t last_status;
  uint32_t last_uart_error_codes;
} plc_rs485_diagnostics_t;

typedef struct
{
  uint8_t address;
  uint8_t command;
  uint8_t payload_len;
  uint8_t payload[PLC_RS485_MAX_PAYLOAD_SIZE];
} plc_rs485_request_t;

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

plc_rs485_status_t plc_rs485_receive_request(plc_rs485_request_t *request,
                                             uint32_t timeout_ms);

plc_rs485_status_t plc_rs485_send_response(uint8_t card_address,
                                           uint8_t command,
                                           const uint8_t *payload,
                                           uint8_t payload_len,
                                           uint32_t timeout_ms);

plc_rs485_status_t plc_rs485_get_card_identity(uint8_t card_address,
                                               plc_rs485_card_identity_t *identity,
                                               uint32_t timeout_ms);

plc_rs485_status_t plc_rs485_read_di(uint8_t card_address,
                                     plc_rs485_di_image_t *image,
                                     uint32_t timeout_ms);

plc_rs485_status_t plc_rs485_write_do(uint8_t card_address,
                                      const plc_rs485_do_image_t *image,
                                      uint32_t timeout_ms);

plc_rs485_status_t plc_rs485_read_ai(uint8_t card_address,
                                     plc_rs485_ai_image_t *image,
                                     uint32_t timeout_ms);

plc_rs485_status_t plc_rs485_write_ao(uint8_t card_address,
                                      const plc_rs485_ao_image_t *image,
                                      uint32_t timeout_ms);

void plc_rs485_get_diagnostics(plc_rs485_diagnostics_t *diagnostics);
void plc_rs485_reset_diagnostics(void);

#ifdef __cplusplus
}
#endif

#endif /* PLC_RS485_H */
