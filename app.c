/**
  ******************************************************************************
  * @file           : app.c
  * @brief          : Application layer for the STM32C5 PLC CPU board.
  ******************************************************************************
  */
#include "app.h"
#include "plc_rs485.h"

#define IO_CARD_ADDRESS          1U
#define IO_CARD_POLL_PERIOD_MS   100U
#define IO_CARD_RESPONSE_TIMEOUT 20U

static plc_rs485_status_t last_bus_status;
static uint8_t input_image[PLC_RS485_MAX_PAYLOAD_SIZE];
static uint8_t input_image_len;

app_status_t app_init(void)
{
  last_bus_status = plc_rs485_init();

  if (last_bus_status != PLC_RS485_OK)
  {
    return EXEC_STATUS_ERROR;
  }

  return EXEC_STATUS_INIT_OK;
}

app_status_t app_process(void)
{
  uint8_t response_len = 0U;

  last_bus_status = plc_rs485_exchange(IO_CARD_ADDRESS,
                                       (uint8_t)PLC_RS485_CMD_READ_INPUTS,
                                       NULL,
                                       0U,
                                       input_image,
                                       sizeof(input_image),
                                       &response_len,
                                       IO_CARD_RESPONSE_TIMEOUT);

  if (last_bus_status == PLC_RS485_OK)
  {
    input_image_len = response_len;
  }

  HAL_Delay(IO_CARD_POLL_PERIOD_MS);

  return (last_bus_status == PLC_RS485_OK) ? EXEC_STATUS_OK : EXEC_STATUS_ERROR;
}

app_status_t app_deinit(void)
{
  plc_rs485_deinit();
  return EXEC_STATUS_OK;
}
