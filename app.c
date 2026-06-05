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
#define IO_CARD_DISCOVERY_RETRY_MS 500U

static plc_rs485_status_t last_bus_status;
static plc_rs485_card_identity_t io_card_identity;
static uint8_t io_card_online;
static plc_rs485_di_image_t digital_inputs;
static plc_rs485_do_image_t digital_outputs;
static plc_rs485_ai_image_t analog_inputs;
static plc_rs485_ao_image_t analog_outputs;

static app_status_t app_discover_io_card(void);
static app_status_t app_poll_io_card(void);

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
  if (io_card_online == 0U)
  {
    return app_discover_io_card();
  }

  return app_poll_io_card();
}

app_status_t app_deinit(void)
{
  plc_rs485_deinit();
  return EXEC_STATUS_OK;
}

static app_status_t app_discover_io_card(void)
{
  last_bus_status = plc_rs485_get_card_identity(IO_CARD_ADDRESS,
                                                &io_card_identity,
                                                IO_CARD_RESPONSE_TIMEOUT);

  if ((last_bus_status == PLC_RS485_OK) &&
      (io_card_identity.protocol_version == 1U) &&
      (io_card_identity.channel_count == PLC_RS485_CHANNEL_COUNT))
  {
    io_card_online = 1U;
    return EXEC_STATUS_OK;
  }

  io_card_online = 0U;
  HAL_Delay(IO_CARD_DISCOVERY_RETRY_MS);

  return EXEC_STATUS_ERROR;
}

static app_status_t app_poll_io_card(void)
{
  if ((io_card_identity.capability_flags & PLC_RS485_CAP_DO) != 0U)
  {
    last_bus_status = plc_rs485_write_do(IO_CARD_ADDRESS,
                                         &digital_outputs,
                                         IO_CARD_RESPONSE_TIMEOUT);
    if (last_bus_status != PLC_RS485_OK)
    {
      io_card_online = 0U;
      return EXEC_STATUS_ERROR;
    }
  }

  if ((io_card_identity.capability_flags & PLC_RS485_CAP_AO) != 0U)
  {
    last_bus_status = plc_rs485_write_ao(IO_CARD_ADDRESS,
                                         &analog_outputs,
                                         IO_CARD_RESPONSE_TIMEOUT);
    if (last_bus_status != PLC_RS485_OK)
    {
      io_card_online = 0U;
      return EXEC_STATUS_ERROR;
    }
  }

  if ((io_card_identity.capability_flags & PLC_RS485_CAP_DI) != 0U)
  {
    last_bus_status = plc_rs485_read_di(IO_CARD_ADDRESS,
                                        &digital_inputs,
                                        IO_CARD_RESPONSE_TIMEOUT);
    if (last_bus_status != PLC_RS485_OK)
    {
      io_card_online = 0U;
      return EXEC_STATUS_ERROR;
    }
  }

  if ((io_card_identity.capability_flags & PLC_RS485_CAP_AI) != 0U)
  {
    last_bus_status = plc_rs485_read_ai(IO_CARD_ADDRESS,
                                        &analog_inputs,
                                        IO_CARD_RESPONSE_TIMEOUT);
    if (last_bus_status != PLC_RS485_OK)
    {
      io_card_online = 0U;
      return EXEC_STATUS_ERROR;
    }
  }

  HAL_Delay(IO_CARD_POLL_PERIOD_MS);
  return EXEC_STATUS_OK;
}
