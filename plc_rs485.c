/**
  ******************************************************************************
  * @file           : plc_rs485.c
  * @brief          : Interrupt-driven RS485 master transport for IO cards.
  ******************************************************************************
  */
#include "plc_rs485.h"
#include "mx_usart2.h"
#include <string.h>

#define PLC_RS485_SOF             0xA5U
#define PLC_RS485_HEADER_SIZE     4U
#define PLC_RS485_CRC_SIZE        2U
#define PLC_RS485_MAX_FRAME_SIZE  (PLC_RS485_HEADER_SIZE + PLC_RS485_MAX_PAYLOAD_SIZE + PLC_RS485_CRC_SIZE)

static hal_uart_handle_t *p_rs485_uart;
static volatile uint8_t tx_complete;
static volatile uint8_t rx_complete;
static volatile uint8_t transfer_error;
static volatile uint32_t rx_frame_size;
static volatile uint32_t last_uart_error_codes;
static plc_rs485_diagnostics_t diagnostics;

/* Reception is armed from the TX-complete interrupt so a fast responder
   cannot get ahead of the receiver between transmit end and RX start. */
static volatile uint8_t arm_rx_after_tx;
static volatile uint8_t rx_arm_failed;
static uint8_t *volatile p_rx_arm_buffer;
static volatile uint32_t rx_arm_buffer_size;

static uint16_t plc_rs485_crc16(const uint8_t *data, size_t len);
static void plc_rs485_record_status(plc_rs485_status_t status);
static void plc_rs485_pack_analog(const uint16_t *channels, uint8_t *payload);
static plc_rs485_status_t plc_rs485_unpack_analog(const uint8_t *payload,
                                                  uint8_t payload_len,
                                                  uint16_t *channels);
static plc_rs485_status_t plc_rs485_build_frame(uint8_t address,
                                                uint8_t command,
                                                const uint8_t *payload,
                                                uint8_t payload_len,
                                                uint8_t *frame,
                                                uint32_t *frame_len);
static plc_rs485_status_t plc_rs485_parse_frame(uint8_t expected_address,
                                                uint8_t expected_command,
                                                const uint8_t *frame,
                                                uint32_t frame_len,
                                                uint8_t *payload,
                                                uint8_t payload_capacity,
                                                uint8_t *payload_len);
static plc_rs485_status_t plc_rs485_parse_request_frame(const uint8_t *frame,
                                                        uint32_t frame_len,
                                                        plc_rs485_request_t *request);
static plc_rs485_status_t plc_rs485_exchange_internal(uint8_t card_address,
                                                      uint8_t command,
                                                      const uint8_t *request_payload,
                                                      uint8_t request_payload_len,
                                                      uint8_t *response_payload,
                                                      uint8_t response_payload_capacity,
                                                      uint8_t *response_payload_len,
                                                      uint32_t timeout_ms);
static plc_rs485_status_t plc_rs485_wait_flag(volatile uint8_t *flag,
                                              uint32_t started_at,
                                              uint32_t timeout_ms);
static void plc_rs485_tx_cplt_callback(hal_uart_handle_t *huart);
static void plc_rs485_rx_cplt_callback(hal_uart_handle_t *huart,
                                       uint32_t size_byte,
                                       hal_uart_rx_event_types_t rx_event);
static void plc_rs485_error_callback(hal_uart_handle_t *huart);

plc_rs485_status_t plc_rs485_init(void)
{
  p_rs485_uart = mx_usart2_uart_init();
  if (p_rs485_uart == NULL)
  {
    return PLC_RS485_NO_UART;
  }

  if (HAL_UART_RegisterTxCpltCallback(p_rs485_uart, plc_rs485_tx_cplt_callback) != HAL_OK)
  {
    return PLC_RS485_ERROR;
  }

  if (HAL_UART_RegisterRxCpltCallback(p_rs485_uart, plc_rs485_rx_cplt_callback) != HAL_OK)
  {
    return PLC_RS485_ERROR;
  }

  if (HAL_UART_RegisterErrorCallback(p_rs485_uart, plc_rs485_error_callback) != HAL_OK)
  {
    return PLC_RS485_ERROR;
  }

  return PLC_RS485_OK;
}

void plc_rs485_deinit(void)
{
  mx_usart2_uart_deinit();
  p_rs485_uart = NULL;
}

void plc_rs485_get_diagnostics(plc_rs485_diagnostics_t *out_diagnostics)
{
  if (out_diagnostics != NULL)
  {
    *out_diagnostics = diagnostics;
  }
}

void plc_rs485_reset_diagnostics(void)
{
  memset(&diagnostics, 0, sizeof(diagnostics));
}

plc_rs485_status_t plc_rs485_exchange(uint8_t card_address,
                                      uint8_t command,
                                      const uint8_t *request_payload,
                                      uint8_t request_payload_len,
                                      uint8_t *response_payload,
                                      uint8_t response_payload_capacity,
                                      uint8_t *response_payload_len,
                                      uint32_t timeout_ms)
{
  plc_rs485_status_t status;

  status = plc_rs485_exchange_internal(card_address,
                                       command,
                                       request_payload,
                                       request_payload_len,
                                       response_payload,
                                       response_payload_capacity,
                                       response_payload_len,
                                       timeout_ms);
  plc_rs485_record_status(status);

  return status;
}

static plc_rs485_status_t plc_rs485_exchange_internal(uint8_t card_address,
                                                      uint8_t command,
                                                      const uint8_t *request_payload,
                                                      uint8_t request_payload_len,
                                                      uint8_t *response_payload,
                                                      uint8_t response_payload_capacity,
                                                      uint8_t *response_payload_len,
                                                      uint32_t timeout_ms)
{
  uint8_t tx_frame[PLC_RS485_MAX_FRAME_SIZE];
  uint8_t rx_frame[PLC_RS485_MAX_FRAME_SIZE];
  uint32_t tx_frame_len = 0U;
  uint32_t started_at;
  plc_rs485_status_t status;

  if (p_rs485_uart == NULL)
  {
    return PLC_RS485_NO_UART;
  }

  if ((response_payload == NULL) || (response_payload_len == NULL))
  {
    return PLC_RS485_BAD_ARGUMENT;
  }

  status = plc_rs485_build_frame(card_address,
                                 command,
                                 request_payload,
                                 request_payload_len,
                                 tx_frame,
                                 &tx_frame_len);
  if (status != PLC_RS485_OK)
  {
    return status;
  }

  *response_payload_len = 0U;
  tx_complete = 0U;
  rx_complete = 0U;
  transfer_error = 0U;
  rx_frame_size = 0U;
  last_uart_error_codes = 0U;
  rx_arm_failed = 0U;
  memset(rx_frame, 0, sizeof(rx_frame));

  p_rx_arm_buffer = rx_frame;
  rx_arm_buffer_size = sizeof(rx_frame);
  arm_rx_after_tx = 1U;

  started_at = HAL_GetTick();

  if (HAL_UART_Transmit_IT(p_rs485_uart, tx_frame, tx_frame_len) != HAL_OK)
  {
    arm_rx_after_tx = 0U;
    return PLC_RS485_ERROR;
  }
  diagnostics.tx_frames++;

  status = plc_rs485_wait_flag(&tx_complete, started_at, timeout_ms);
  if (status != PLC_RS485_OK)
  {
    arm_rx_after_tx = 0U;
    (void)HAL_UART_AbortTransmit(p_rs485_uart);
    (void)HAL_UART_AbortReceive(p_rs485_uart);
    return status;
  }

  if (transfer_error != 0U)
  {
    (void)HAL_UART_AbortReceive(p_rs485_uart);
    return PLC_RS485_ERROR;
  }

  if (rx_arm_failed != 0U)
  {
    return PLC_RS485_ERROR;
  }

  status = plc_rs485_wait_flag(&rx_complete, started_at, timeout_ms);
  if (status != PLC_RS485_OK)
  {
    (void)HAL_UART_AbortReceive(p_rs485_uart);
    return status;
  }

  if (transfer_error != 0U)
  {
    return PLC_RS485_ERROR;
  }

  diagnostics.rx_frames++;

  return plc_rs485_parse_frame(card_address,
                               command,
                               rx_frame,
                               rx_frame_size,
                               response_payload,
                               response_payload_capacity,
                               response_payload_len);
}

plc_rs485_status_t plc_rs485_receive_request(plc_rs485_request_t *request,
                                             uint32_t timeout_ms)
{
  uint8_t rx_frame[PLC_RS485_MAX_FRAME_SIZE];
  plc_rs485_status_t status;

  if (p_rs485_uart == NULL)
  {
    plc_rs485_record_status(PLC_RS485_NO_UART);
    return PLC_RS485_NO_UART;
  }

  if (request == NULL)
  {
    plc_rs485_record_status(PLC_RS485_BAD_ARGUMENT);
    return PLC_RS485_BAD_ARGUMENT;
  }

  rx_complete = 0U;
  transfer_error = 0U;
  rx_frame_size = 0U;
  last_uart_error_codes = 0U;
  memset(rx_frame, 0, sizeof(rx_frame));
  memset(request, 0, sizeof(*request));

  if (HAL_UART_ReceiveToIdle_IT(p_rs485_uart, rx_frame, sizeof(rx_frame)) != HAL_OK)
  {
    plc_rs485_record_status(PLC_RS485_ERROR);
    return PLC_RS485_ERROR;
  }

  status = plc_rs485_wait_flag(&rx_complete, HAL_GetTick(), timeout_ms);
  if (status != PLC_RS485_OK)
  {
    (void)HAL_UART_AbortReceive(p_rs485_uart);
    plc_rs485_record_status(status);
    return status;
  }

  if (transfer_error != 0U)
  {
    plc_rs485_record_status(PLC_RS485_ERROR);
    return PLC_RS485_ERROR;
  }

  diagnostics.rx_frames++;
  status = plc_rs485_parse_request_frame(rx_frame, rx_frame_size, request);
  plc_rs485_record_status(status);

  return status;
}

plc_rs485_status_t plc_rs485_send_response(uint8_t card_address,
                                           uint8_t command,
                                           const uint8_t *payload,
                                           uint8_t payload_len,
                                           uint32_t timeout_ms)
{
  uint8_t tx_frame[PLC_RS485_MAX_FRAME_SIZE];
  uint32_t tx_frame_len = 0U;
  plc_rs485_status_t status;

  if (p_rs485_uart == NULL)
  {
    plc_rs485_record_status(PLC_RS485_NO_UART);
    return PLC_RS485_NO_UART;
  }

  status = plc_rs485_build_frame(card_address,
                                 command,
                                 payload,
                                 payload_len,
                                 tx_frame,
                                 &tx_frame_len);
  if (status != PLC_RS485_OK)
  {
    plc_rs485_record_status(status);
    return status;
  }

  tx_complete = 0U;
  transfer_error = 0U;
  last_uart_error_codes = 0U;

  if (HAL_UART_Transmit_IT(p_rs485_uart, tx_frame, tx_frame_len) != HAL_OK)
  {
    plc_rs485_record_status(PLC_RS485_ERROR);
    return PLC_RS485_ERROR;
  }
  diagnostics.tx_frames++;

  status = plc_rs485_wait_flag(&tx_complete, HAL_GetTick(), timeout_ms);
  if (status != PLC_RS485_OK)
  {
    (void)HAL_UART_AbortTransmit(p_rs485_uart);
  }

  plc_rs485_record_status(status);
  return status;
}

plc_rs485_status_t plc_rs485_get_card_identity(uint8_t card_address,
                                               plc_rs485_card_identity_t *identity,
                                               uint32_t timeout_ms)
{
  uint8_t payload[PLC_RS485_MAX_PAYLOAD_SIZE];
  uint8_t payload_len = 0U;
  plc_rs485_status_t status;

  if (identity == NULL)
  {
    plc_rs485_record_status(PLC_RS485_BAD_ARGUMENT);
    return PLC_RS485_BAD_ARGUMENT;
  }

  status = plc_rs485_exchange_internal(card_address,
                                       (uint8_t)PLC_RS485_CMD_GET_ID,
                                       NULL,
                                       0U,
                                       payload,
                                       sizeof(payload),
                                       &payload_len,
                                       timeout_ms);
  if ((status == PLC_RS485_OK) && (payload_len != sizeof(plc_rs485_card_identity_t)))
  {
    status = PLC_RS485_UNEXPECTED_RESPONSE;
  }
  plc_rs485_record_status(status);
  if (status != PLC_RS485_OK)
  {
    return status;
  }

  memcpy(identity, payload, sizeof(*identity));
  return PLC_RS485_OK;
}

static plc_rs485_status_t plc_rs485_parse_request_frame(const uint8_t *frame,
                                                        uint32_t frame_len,
                                                        plc_rs485_request_t *request)
{
  uint8_t len;
  uint16_t received_crc;
  uint16_t calculated_crc;
  uint32_t expected_frame_len;

  if ((frame == NULL) || (request == NULL))
  {
    return PLC_RS485_BAD_ARGUMENT;
  }

  if (frame_len < (PLC_RS485_HEADER_SIZE + PLC_RS485_CRC_SIZE))
  {
    return PLC_RS485_BAD_FRAME;
  }

  if (frame[0] != PLC_RS485_SOF)
  {
    return PLC_RS485_BAD_FRAME;
  }

  len = frame[3];
  if (len > PLC_RS485_MAX_PAYLOAD_SIZE)
  {
    return PLC_RS485_BAD_FRAME;
  }

  expected_frame_len = PLC_RS485_HEADER_SIZE + len + PLC_RS485_CRC_SIZE;
  if (frame_len != expected_frame_len)
  {
    return PLC_RS485_BAD_FRAME;
  }

  received_crc = (uint16_t)frame[PLC_RS485_HEADER_SIZE + len] |
                 ((uint16_t)frame[PLC_RS485_HEADER_SIZE + len + 1U] << 8U);
  calculated_crc = plc_rs485_crc16(frame, PLC_RS485_HEADER_SIZE + len);
  if (received_crc != calculated_crc)
  {
    return PLC_RS485_BAD_CRC;
  }

  request->address = frame[1];
  request->command = frame[2];
  request->payload_len = len;
  if (len != 0U)
  {
    memcpy(request->payload, &frame[PLC_RS485_HEADER_SIZE], len);
  }

  return PLC_RS485_OK;
}

plc_rs485_status_t plc_rs485_read_di(uint8_t card_address,
                                     plc_rs485_di_image_t *image,
                                     uint32_t timeout_ms)
{
  uint8_t payload[PLC_RS485_DI_PAYLOAD_SIZE];
  uint8_t payload_len = 0U;
  plc_rs485_status_t status;

  if (image == NULL)
  {
    plc_rs485_record_status(PLC_RS485_BAD_ARGUMENT);
    return PLC_RS485_BAD_ARGUMENT;
  }

  status = plc_rs485_exchange_internal(card_address,
                                       (uint8_t)PLC_RS485_CMD_READ_DI,
                                       NULL,
                                       0U,
                                       payload,
                                       sizeof(payload),
                                       &payload_len,
                                       timeout_ms);
  if ((status == PLC_RS485_OK) && (payload_len != PLC_RS485_DI_PAYLOAD_SIZE))
  {
    status = PLC_RS485_UNEXPECTED_RESPONSE;
  }
  plc_rs485_record_status(status);
  if (status != PLC_RS485_OK)
  {
    return status;
  }

  image->bits = payload[0];
  return PLC_RS485_OK;
}

plc_rs485_status_t plc_rs485_write_do(uint8_t card_address,
                                      const plc_rs485_do_image_t *image,
                                      uint32_t timeout_ms)
{
  uint8_t request[PLC_RS485_DO_PAYLOAD_SIZE];
  uint8_t response[PLC_RS485_DO_PAYLOAD_SIZE];
  uint8_t response_len = 0U;
  plc_rs485_status_t status;

  if (image == NULL)
  {
    plc_rs485_record_status(PLC_RS485_BAD_ARGUMENT);
    return PLC_RS485_BAD_ARGUMENT;
  }

  request[0] = image->bits;
  status = plc_rs485_exchange_internal(card_address,
                                       (uint8_t)PLC_RS485_CMD_WRITE_DO,
                                       request,
                                       sizeof(request),
                                       response,
                                       sizeof(response),
                                       &response_len,
                                       timeout_ms);
  if ((status == PLC_RS485_OK) &&
      ((response_len != PLC_RS485_DO_PAYLOAD_SIZE) || (response[0] != image->bits)))
  {
    status = PLC_RS485_UNEXPECTED_RESPONSE;
  }
  plc_rs485_record_status(status);

  return status;
}

plc_rs485_status_t plc_rs485_read_ai(uint8_t card_address,
                                     plc_rs485_ai_image_t *image,
                                     uint32_t timeout_ms)
{
  uint8_t payload[PLC_RS485_AI_PAYLOAD_SIZE];
  uint8_t payload_len = 0U;
  plc_rs485_status_t status;

  if (image == NULL)
  {
    plc_rs485_record_status(PLC_RS485_BAD_ARGUMENT);
    return PLC_RS485_BAD_ARGUMENT;
  }

  status = plc_rs485_exchange_internal(card_address,
                                       (uint8_t)PLC_RS485_CMD_READ_AI,
                                       NULL,
                                       0U,
                                       payload,
                                       sizeof(payload),
                                       &payload_len,
                                       timeout_ms);
  if (status == PLC_RS485_OK)
  {
    status = plc_rs485_unpack_analog(payload, payload_len, image->channel);
  }
  plc_rs485_record_status(status);

  return status;
}

plc_rs485_status_t plc_rs485_write_ao(uint8_t card_address,
                                      const plc_rs485_ao_image_t *image,
                                      uint32_t timeout_ms)
{
  uint8_t request[PLC_RS485_AO_PAYLOAD_SIZE];
  uint8_t response[PLC_RS485_AO_PAYLOAD_SIZE];
  uint8_t response_len = 0U;
  plc_rs485_status_t status;

  if (image == NULL)
  {
    plc_rs485_record_status(PLC_RS485_BAD_ARGUMENT);
    return PLC_RS485_BAD_ARGUMENT;
  }

  plc_rs485_pack_analog(image->channel, request);
  status = plc_rs485_exchange_internal(card_address,
                                       (uint8_t)PLC_RS485_CMD_WRITE_AO,
                                       request,
                                       sizeof(request),
                                       response,
                                       sizeof(response),
                                       &response_len,
                                       timeout_ms);
  if ((status == PLC_RS485_OK) &&
      ((response_len != PLC_RS485_AO_PAYLOAD_SIZE) || (memcmp(response, request, sizeof(request)) != 0)))
  {
    status = PLC_RS485_UNEXPECTED_RESPONSE;
  }
  plc_rs485_record_status(status);

  return status;
}

static plc_rs485_status_t plc_rs485_build_frame(uint8_t address,
                                                uint8_t command,
                                                const uint8_t *payload,
                                                uint8_t payload_len,
                                                uint8_t *frame,
                                                uint32_t *frame_len)
{
  uint16_t crc;

  if ((frame == NULL) || (frame_len == NULL))
  {
    return PLC_RS485_BAD_ARGUMENT;
  }

  if ((payload_len > PLC_RS485_MAX_PAYLOAD_SIZE) || ((payload == NULL) && (payload_len != 0U)))
  {
    return PLC_RS485_BAD_ARGUMENT;
  }

  frame[0] = PLC_RS485_SOF;
  frame[1] = address;
  frame[2] = command;
  frame[3] = payload_len;

  if (payload_len != 0U)
  {
    memcpy(&frame[PLC_RS485_HEADER_SIZE], payload, payload_len);
  }

  crc = plc_rs485_crc16(frame, PLC_RS485_HEADER_SIZE + payload_len);
  frame[PLC_RS485_HEADER_SIZE + payload_len] = (uint8_t)(crc & 0xFFU);
  frame[PLC_RS485_HEADER_SIZE + payload_len + 1U] = (uint8_t)(crc >> 8U);
  *frame_len = PLC_RS485_HEADER_SIZE + payload_len + PLC_RS485_CRC_SIZE;

  return PLC_RS485_OK;
}

static void plc_rs485_record_status(plc_rs485_status_t status)
{
  diagnostics.last_status = status;
  diagnostics.last_uart_error_codes = last_uart_error_codes;

  switch (status)
  {
    case PLC_RS485_OK:
      diagnostics.successful_exchanges++;
      break;
    case PLC_RS485_TIMEOUT:
      diagnostics.timeout_errors++;
      if (rx_complete == 0U)
      {
        diagnostics.no_response_errors++;
      }
      break;
    case PLC_RS485_BAD_FRAME:
      diagnostics.bad_frame_errors++;
      break;
    case PLC_RS485_BAD_CRC:
      diagnostics.bad_crc_errors++;
      break;
    case PLC_RS485_UNEXPECTED_RESPONSE:
      diagnostics.unexpected_response_errors++;
      break;
    case PLC_RS485_BAD_ARGUMENT:
      diagnostics.argument_errors++;
      break;
    case PLC_RS485_ERROR:
      diagnostics.uart_errors++;
      break;
    default:
      break;
  }
}

static void plc_rs485_pack_analog(const uint16_t *channels, uint8_t *payload)
{
  uint16_t value;

  for (uint8_t channel = 0U; channel < PLC_RS485_CHANNEL_COUNT; channel++)
  {
    value = channels[channel] & PLC_RS485_ANALOG_MAX_14BIT;
    payload[channel * 2U] = (uint8_t)(value & 0xFFU);
    payload[(channel * 2U) + 1U] = (uint8_t)(value >> 8U);
  }
}

static plc_rs485_status_t plc_rs485_unpack_analog(const uint8_t *payload,
                                                  uint8_t payload_len,
                                                  uint16_t *channels)
{
  if ((payload == NULL) || (channels == NULL))
  {
    return PLC_RS485_BAD_ARGUMENT;
  }

  if (payload_len != PLC_RS485_AI_PAYLOAD_SIZE)
  {
    return PLC_RS485_UNEXPECTED_RESPONSE;
  }

  for (uint8_t channel = 0U; channel < PLC_RS485_CHANNEL_COUNT; channel++)
  {
    channels[channel] = ((uint16_t)payload[channel * 2U] |
                        ((uint16_t)payload[(channel * 2U) + 1U] << 8U)) &
                        PLC_RS485_ANALOG_MAX_14BIT;
  }

  return PLC_RS485_OK;
}

static plc_rs485_status_t plc_rs485_parse_frame(uint8_t expected_address,
                                                uint8_t expected_command,
                                                const uint8_t *frame,
                                                uint32_t frame_len,
                                                uint8_t *payload,
                                                uint8_t payload_capacity,
                                                uint8_t *payload_len)
{
  uint8_t len;
  uint16_t received_crc;
  uint16_t calculated_crc;
  uint32_t expected_frame_len;

  if ((frame == NULL) || (payload == NULL) || (payload_len == NULL))
  {
    return PLC_RS485_BAD_ARGUMENT;
  }

  if (frame_len < (PLC_RS485_HEADER_SIZE + PLC_RS485_CRC_SIZE))
  {
    return PLC_RS485_BAD_FRAME;
  }

  if ((frame[0] != PLC_RS485_SOF) || (frame[1] != expected_address) || (frame[2] != expected_command))
  {
    return PLC_RS485_BAD_FRAME;
  }

  len = frame[3];
  if ((len > PLC_RS485_MAX_PAYLOAD_SIZE) || (len > payload_capacity))
  {
    return PLC_RS485_BAD_FRAME;
  }

  expected_frame_len = PLC_RS485_HEADER_SIZE + len + PLC_RS485_CRC_SIZE;
  if (frame_len != expected_frame_len)
  {
    return PLC_RS485_BAD_FRAME;
  }

  received_crc = (uint16_t)frame[PLC_RS485_HEADER_SIZE + len] |
                 ((uint16_t)frame[PLC_RS485_HEADER_SIZE + len + 1U] << 8U);
  calculated_crc = plc_rs485_crc16(frame, PLC_RS485_HEADER_SIZE + len);

  if (received_crc != calculated_crc)
  {
    return PLC_RS485_BAD_CRC;
  }

  if (len != 0U)
  {
    memcpy(payload, &frame[PLC_RS485_HEADER_SIZE], len);
  }
  *payload_len = len;

  return PLC_RS485_OK;
}

static uint16_t plc_rs485_crc16(const uint8_t *data, size_t len)
{
  uint16_t crc = 0xFFFFU;

  for (size_t i = 0U; i < len; i++)
  {
    crc ^= data[i];
    for (uint8_t bit = 0U; bit < 8U; bit++)
    {
      if ((crc & 0x0001U) != 0U)
      {
        crc = (uint16_t)((crc >> 1U) ^ 0xA001U);
      }
      else
      {
        crc >>= 1U;
      }
    }
  }

  return crc;
}

static plc_rs485_status_t plc_rs485_wait_flag(volatile uint8_t *flag,
                                              uint32_t started_at,
                                              uint32_t timeout_ms)
{
  while ((*flag == 0U) && (transfer_error == 0U))
  {
    if ((HAL_GetTick() - started_at) >= timeout_ms)
    {
      return PLC_RS485_TIMEOUT;
    }
    __WFI();
  }

  if (transfer_error != 0U)
  {
    return PLC_RS485_ERROR;
  }

  return PLC_RS485_OK;
}

static void plc_rs485_tx_cplt_callback(hal_uart_handle_t *huart)
{
  if (arm_rx_after_tx != 0U)
  {
    arm_rx_after_tx = 0U;
    if (HAL_UART_ReceiveToIdle_IT(huart, p_rx_arm_buffer, rx_arm_buffer_size) != HAL_OK)
    {
      rx_arm_failed = 1U;
    }
  }
  /* Set last so a woken waiter observes the receiver already armed. */
  tx_complete = 1U;
}

static void plc_rs485_rx_cplt_callback(hal_uart_handle_t *huart,
                                       uint32_t size_byte,
                                       hal_uart_rx_event_types_t rx_event)
{
  (void)huart;
  (void)rx_event;
  rx_frame_size = size_byte;
  rx_complete = 1U;
}

static void plc_rs485_error_callback(hal_uart_handle_t *huart)
{
#if defined(USE_HAL_UART_GET_LAST_ERRORS) && (USE_HAL_UART_GET_LAST_ERRORS == 1)
  last_uart_error_codes = HAL_UART_GetLastErrorCodes(huart);
#else
  (void)huart;
  last_uart_error_codes = 0U;
#endif
  transfer_error = 1U;
}
