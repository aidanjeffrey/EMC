/**
  ******************************************************************************
  * @file           : app.c
  * @brief          : Application layer for the STM32C5 PLC CPU board.
  ******************************************************************************
  */
#include "app.h"
#include "plc_rs485.h"

#if (PLC_FIRMWARE_ROLE_DI_CARD == 1)

#define DI_CARD_ADDRESS          ((uint8_t)PLC_CARD_ADDRESS)
#define DI_CARD_RESPONSE_TIMEOUT 20U
#define DI_CARD_RX_TIMEOUT       100U
#define DI_CARD_INPUT_PINS       (HAL_GPIO_PIN_0 | HAL_GPIO_PIN_1 | HAL_GPIO_PIN_2 | HAL_GPIO_PIN_3 | \
                                  HAL_GPIO_PIN_4 | HAL_GPIO_PIN_5 | HAL_GPIO_PIN_6 | HAL_GPIO_PIN_7)

static const plc_rs485_card_identity_t di_card_identity =
{
  .protocol_version = PLC_RS485_PROTOCOL_VERSION,
  .card_type = PLC_RS485_CARD_TYPE_DI,
  .firmware_major = 0U,
  .firmware_minor = 1U,
  .hardware_revision = 1U,
  .channel_count = PLC_RS485_CHANNEL_COUNT,
  .capability_flags = PLC_RS485_CAP_DI,
  .input_payload_size = PLC_RS485_DI_PAYLOAD_SIZE,
  .output_payload_size = 0U,
  .analog_resolution_bits = 0U
};

static plc_rs485_status_t last_bus_status;

static system_status_t di_card_gpio_init(void);
static uint8_t di_card_read_inputs(void);
static void di_card_handle_request(const plc_rs485_request_t *request);

app_status_t app_init(void)
{
  if (di_card_gpio_init() != SYSTEM_OK)
  {
    return EXEC_STATUS_ERROR;
  }

  last_bus_status = plc_rs485_init();
  if (last_bus_status != PLC_RS485_OK)
  {
    return EXEC_STATUS_ERROR;
  }

  return EXEC_STATUS_INIT_OK;
}

app_status_t app_process(void)
{
  plc_rs485_request_t request;

  last_bus_status = plc_rs485_receive_request(&request, DI_CARD_RX_TIMEOUT);
  if (last_bus_status == PLC_RS485_TIMEOUT)
  {
    return EXEC_STATUS_OK;
  }

  if (last_bus_status != PLC_RS485_OK)
  {
    return EXEC_STATUS_ERROR;
  }

  if (request.address == DI_CARD_ADDRESS)
  {
    di_card_handle_request(&request);
  }

  return EXEC_STATUS_OK;
}

app_status_t app_deinit(void)
{
  plc_rs485_deinit();
  return EXEC_STATUS_OK;
}

static system_status_t di_card_gpio_init(void)
{
  hal_gpio_config_t gpio_config;

  HAL_RCC_GPIOB_EnableClock();

  gpio_config.mode = HAL_GPIO_MODE_INPUT;
  gpio_config.pull = HAL_GPIO_PULL_DOWN;
  gpio_config.speed = HAL_GPIO_SPEED_FREQ_LOW;
  gpio_config.output_type = HAL_GPIO_OUTPUT_PUSHPULL;

  if (HAL_GPIO_Init(HAL_GPIOB, DI_CARD_INPUT_PINS, &gpio_config) != HAL_OK)
  {
    return SYSTEM_PERIPHERAL_ERROR;
  }

  return SYSTEM_OK;
}

static uint8_t di_card_read_inputs(void)
{
  uint8_t inputs = 0U;

  for (uint8_t channel = 0U; channel < PLC_RS485_CHANNEL_COUNT; channel++)
  {
    if (HAL_GPIO_ReadPin(HAL_GPIOB, (uint32_t)HAL_GPIO_PIN_0 << channel) == HAL_GPIO_PIN_SET)
    {
      inputs |= (uint8_t)(1U << channel);
    }
  }

  return inputs;
}

static void di_card_handle_request(const plc_rs485_request_t *request)
{
  uint8_t payload[PLC_RS485_DI_PAYLOAD_SIZE];

  switch ((plc_rs485_command_t)request->command)
  {
    case PLC_RS485_CMD_GET_ID:
      if (request->payload_len == 0U)
      {
        (void)plc_rs485_send_response(DI_CARD_ADDRESS,
                                      request->command,
                                      (const uint8_t *)&di_card_identity,
                                      (uint8_t)sizeof(di_card_identity),
                                      DI_CARD_RESPONSE_TIMEOUT);
      }
      break;

    case PLC_RS485_CMD_READ_DI:
      if (request->payload_len == 0U)
      {
        payload[0] = di_card_read_inputs();
        (void)plc_rs485_send_response(DI_CARD_ADDRESS,
                                      request->command,
                                      payload,
                                      sizeof(payload),
                                      DI_CARD_RESPONSE_TIMEOUT);
      }
      break;

    default:
      break;
  }
}

#else /* PLC_FIRMWARE_ROLE_DI_CARD */

#define IO_CARD_ADDRESS          ((uint8_t)PLC_CARD_ADDRESS)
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

#endif /* PLC_FIRMWARE_ROLE_DI_CARD */
