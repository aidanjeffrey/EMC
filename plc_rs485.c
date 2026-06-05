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

static uint16_t plc_rs485_crc16(const uint8_t *data, size_t len);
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
static plc_rs485_status_t plc_rs485_wait_flag(volatile uint8_t *flag, uint32_t timeout_ms);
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

plc_rs485_status_t plc_rs485_exchange(uint8_t card_address,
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
  memset(rx_frame, 0, sizeof(rx_frame));

  if (HAL_UART_Transmit_IT(p_rs485_uart, tx_frame, tx_frame_len) != HAL_OK)
  {
    return PLC_RS485_ERROR;
  }

  status = plc_rs485_wait_flag(&tx_complete, timeout_ms);
  if (status != PLC_RS485_OK)
  {
    (void)HAL_UART_AbortTransmit(p_rs485_uart);
    return status;
  }

  if (transfer_error != 0U)
  {
    return PLC_RS485_ERROR;
  }

  if (HAL_UART_ReceiveToIdle_IT(p_rs485_uart, rx_frame, sizeof(rx_frame)) != HAL_OK)
  {
    return PLC_RS485_ERROR;
  }

  status = plc_rs485_wait_flag(&rx_complete, timeout_ms);
  if (status != PLC_RS485_OK)
  {
    (void)HAL_UART_AbortReceive(p_rs485_uart);
    return status;
  }

  if (transfer_error != 0U)
  {
    return PLC_RS485_ERROR;
  }

  return plc_rs485_parse_frame(card_address,
                               command,
                               rx_frame,
                               rx_frame_size,
                               response_payload,
                               response_payload_capacity,
                               response_payload_len);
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

static plc_rs485_status_t plc_rs485_wait_flag(volatile uint8_t *flag, uint32_t timeout_ms)
{
  uint32_t started_at = HAL_GetTick();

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
  (void)huart;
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
  (void)huart;
  transfer_error = 1U;
}
