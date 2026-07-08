/**
  ******************************************************************************
  * @file           : app.c
  * @brief          : Application layer for the STM32C5 PLC CPU board.
  ******************************************************************************
  */
#include "app.h"
#include "plc_rs485.h"
#include "usb_cdc.h"
#include <string.h>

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
#define USB_CPU_ADDRESS          0U
#define USB_FRAME_SOF            0xA5U
#define USB_FRAME_HEADER_SIZE    4U
#define USB_FRAME_CRC_SIZE       2U
#define USB_FRAME_MAX_SIZE       (USB_FRAME_HEADER_SIZE + PLC_RS485_MAX_PAYLOAD_SIZE + USB_FRAME_CRC_SIZE)

static plc_rs485_status_t last_bus_status;
static plc_rs485_card_identity_t io_card_identity;
static uint8_t io_card_online;
static plc_rs485_di_image_t digital_inputs;
static plc_rs485_do_image_t digital_outputs;
static plc_rs485_ai_image_t analog_inputs;
static plc_rs485_ao_image_t analog_outputs;

static app_status_t app_discover_io_card(void);
static app_status_t app_poll_io_card(void);
static void app_snapshot_outputs(plc_rs485_do_image_t *do_image, plc_rs485_ao_image_t *ao_image);
static void app_publish_analog_inputs(const plc_rs485_ai_image_t *ai_image);
static void app_usb_frame_handler(const uint8_t *frame,
                                  uint32_t frame_len,
                                  uint8_t *response,
                                  uint32_t response_capacity,
                                  uint32_t *response_len);
static uint16_t app_usb_crc16(const uint8_t *data, uint32_t len);
static uint8_t app_usb_build_frame(uint8_t address,
                                   uint8_t command,
                                   const uint8_t *payload,
                                   uint8_t payload_len,
                                   uint8_t *frame,
                                   uint32_t frame_capacity,
                                   uint32_t *frame_len);
static uint8_t app_usb_parse_frame(const uint8_t *frame,
                                   uint32_t frame_len,
                                   uint8_t *address,
                                   uint8_t *command,
                                   uint8_t *payload,
                                   uint8_t *payload_len);
static void app_usb_pack_analog(const uint16_t *channels, uint8_t *payload);
static uint8_t app_usb_unpack_analog(const uint8_t *payload, uint8_t payload_len, uint16_t *channels);

static const plc_rs485_card_identity_t cpu_usb_identity =
{
  .protocol_version = PLC_RS485_PROTOCOL_VERSION,
  .card_type = PLC_RS485_CARD_TYPE_UNKNOWN,
  .firmware_major = 0U,
  .firmware_minor = 1U,
  .hardware_revision = 1U,
  .channel_count = PLC_RS485_CHANNEL_COUNT,
  .capability_flags = PLC_RS485_CAP_DI | PLC_RS485_CAP_DO | PLC_RS485_CAP_AI | PLC_RS485_CAP_AO,
  .input_payload_size = PLC_RS485_DI_PAYLOAD_SIZE + PLC_RS485_AI_PAYLOAD_SIZE,
  .output_payload_size = PLC_RS485_DO_PAYLOAD_SIZE + PLC_RS485_AO_PAYLOAD_SIZE,
  .analog_resolution_bits = 14U
};

app_status_t app_init(void)
{
  last_bus_status = plc_rs485_init();

  if (last_bus_status != PLC_RS485_OK)
  {
    return EXEC_STATUS_ERROR;
  }

  if (usb_cdc_init(app_usb_frame_handler) != EXEC_STATUS_INIT_OK)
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
  usb_cdc_deinit();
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
  plc_rs485_do_image_t do_snapshot;
  plc_rs485_ao_image_t ao_snapshot;
  plc_rs485_di_image_t di_local;
  plc_rs485_ai_image_t ai_local;

  /* The USB frame handler updates the output images from interrupt context,
     so exchange consistent local copies instead of the shared images. */
  app_snapshot_outputs(&do_snapshot, &ao_snapshot);

  if ((io_card_identity.capability_flags & PLC_RS485_CAP_DO) != 0U)
  {
    last_bus_status = plc_rs485_write_do(IO_CARD_ADDRESS,
                                         &do_snapshot,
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
                                         &ao_snapshot,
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
                                        &di_local,
                                        IO_CARD_RESPONSE_TIMEOUT);
    if (last_bus_status != PLC_RS485_OK)
    {
      io_card_online = 0U;
      return EXEC_STATUS_ERROR;
    }
    digital_inputs.bits = di_local.bits;
  }

  if ((io_card_identity.capability_flags & PLC_RS485_CAP_AI) != 0U)
  {
    last_bus_status = plc_rs485_read_ai(IO_CARD_ADDRESS,
                                        &ai_local,
                                        IO_CARD_RESPONSE_TIMEOUT);
    if (last_bus_status != PLC_RS485_OK)
    {
      io_card_online = 0U;
      return EXEC_STATUS_ERROR;
    }
    app_publish_analog_inputs(&ai_local);
  }

  HAL_Delay(IO_CARD_POLL_PERIOD_MS);
  return EXEC_STATUS_OK;
}

static void app_snapshot_outputs(plc_rs485_do_image_t *do_image, plc_rs485_ao_image_t *ao_image)
{
  uint32_t primask = __get_PRIMASK();

  __disable_irq();
  *do_image = digital_outputs;
  *ao_image = analog_outputs;
  __set_PRIMASK(primask);
}

static void app_publish_analog_inputs(const plc_rs485_ai_image_t *ai_image)
{
  uint32_t primask = __get_PRIMASK();

  __disable_irq();
  analog_inputs = *ai_image;
  __set_PRIMASK(primask);
}

static void app_usb_frame_handler(const uint8_t *frame,
                                  uint32_t frame_len,
                                  uint8_t *response,
                                  uint32_t response_capacity,
                                  uint32_t *response_len)
{
  uint8_t address;
  uint8_t command;
  uint8_t payload_len;
  uint8_t payload[PLC_RS485_MAX_PAYLOAD_SIZE];
  uint8_t response_payload[PLC_RS485_MAX_PAYLOAD_SIZE];
  uint8_t response_payload_len = 0U;

  *response_len = 0U;

  if (app_usb_parse_frame(frame, frame_len, &address, &command, payload, &payload_len) == 0U)
  {
    return;
  }

  if (address != USB_CPU_ADDRESS)
  {
    return;
  }

  switch ((plc_rs485_command_t)command)
  {
    case PLC_RS485_CMD_GET_ID:
      if (payload_len == 0U)
      {
        memcpy(response_payload, &cpu_usb_identity, sizeof(cpu_usb_identity));
        response_payload_len = (uint8_t)sizeof(cpu_usb_identity);
      }
      break;

    case PLC_RS485_CMD_READ_DI:
      if (payload_len == 0U)
      {
        response_payload[0] = digital_inputs.bits;
        response_payload_len = PLC_RS485_DI_PAYLOAD_SIZE;
      }
      break;

    case PLC_RS485_CMD_WRITE_DO:
      if (payload_len == PLC_RS485_DO_PAYLOAD_SIZE)
      {
        digital_outputs.bits = payload[0];
        response_payload[0] = digital_outputs.bits;
        response_payload_len = PLC_RS485_DO_PAYLOAD_SIZE;
      }
      break;

    case PLC_RS485_CMD_READ_AI:
      if (payload_len == 0U)
      {
        app_usb_pack_analog(analog_inputs.channel, response_payload);
        response_payload_len = PLC_RS485_AI_PAYLOAD_SIZE;
      }
      break;

    case PLC_RS485_CMD_WRITE_AO:
      if (app_usb_unpack_analog(payload, payload_len, analog_outputs.channel) != 0U)
      {
        app_usb_pack_analog(analog_outputs.channel, response_payload);
        response_payload_len = PLC_RS485_AO_PAYLOAD_SIZE;
      }
      break;

    default:
      break;
  }

  if (response_payload_len != 0U)
  {
    (void)app_usb_build_frame(address,
                              command,
                              response_payload,
                              response_payload_len,
                              response,
                              response_capacity,
                              response_len);
  }
}

static uint16_t app_usb_crc16(const uint8_t *data, uint32_t len)
{
  uint16_t crc = 0xFFFFU;

  for (uint32_t i = 0U; i < len; i++)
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

static uint8_t app_usb_build_frame(uint8_t address,
                                   uint8_t command,
                                   const uint8_t *payload,
                                   uint8_t payload_len,
                                   uint8_t *frame,
                                   uint32_t frame_capacity,
                                   uint32_t *frame_len)
{
  uint16_t crc;
  uint32_t required_len = USB_FRAME_HEADER_SIZE + payload_len + USB_FRAME_CRC_SIZE;

  if ((frame == NULL) || (frame_len == NULL) || (required_len > frame_capacity))
  {
    return 0U;
  }

  frame[0] = USB_FRAME_SOF;
  frame[1] = address;
  frame[2] = command;
  frame[3] = payload_len;
  if (payload_len != 0U)
  {
    memcpy(&frame[USB_FRAME_HEADER_SIZE], payload, payload_len);
  }

  crc = app_usb_crc16(frame, USB_FRAME_HEADER_SIZE + payload_len);
  frame[USB_FRAME_HEADER_SIZE + payload_len] = (uint8_t)(crc & 0xFFU);
  frame[USB_FRAME_HEADER_SIZE + payload_len + 1U] = (uint8_t)(crc >> 8U);
  *frame_len = required_len;

  return 1U;
}

static uint8_t app_usb_parse_frame(const uint8_t *frame,
                                   uint32_t frame_len,
                                   uint8_t *address,
                                   uint8_t *command,
                                   uint8_t *payload,
                                   uint8_t *payload_len)
{
  uint16_t received_crc;
  uint16_t calculated_crc;
  uint32_t expected_len;

  if ((frame == NULL) || (address == NULL) || (command == NULL) ||
      (payload == NULL) || (payload_len == NULL) ||
      (frame_len < (USB_FRAME_HEADER_SIZE + USB_FRAME_CRC_SIZE)) ||
      (frame_len > USB_FRAME_MAX_SIZE) ||
      (frame[0] != USB_FRAME_SOF))
  {
    return 0U;
  }

  *payload_len = frame[3];
  if (*payload_len > PLC_RS485_MAX_PAYLOAD_SIZE)
  {
    return 0U;
  }

  expected_len = USB_FRAME_HEADER_SIZE + *payload_len + USB_FRAME_CRC_SIZE;
  if (frame_len != expected_len)
  {
    return 0U;
  }

  received_crc = (uint16_t)frame[USB_FRAME_HEADER_SIZE + *payload_len] |
                 ((uint16_t)frame[USB_FRAME_HEADER_SIZE + *payload_len + 1U] << 8U);
  calculated_crc = app_usb_crc16(frame, USB_FRAME_HEADER_SIZE + *payload_len);
  if (received_crc != calculated_crc)
  {
    return 0U;
  }

  *address = frame[1];
  *command = frame[2];
  if (*payload_len != 0U)
  {
    memcpy(payload, &frame[USB_FRAME_HEADER_SIZE], *payload_len);
  }

  return 1U;
}

static void app_usb_pack_analog(const uint16_t *channels, uint8_t *payload)
{
  uint16_t value;

  for (uint8_t channel = 0U; channel < PLC_RS485_CHANNEL_COUNT; channel++)
  {
    value = channels[channel] & PLC_RS485_ANALOG_MAX_14BIT;
    payload[channel * 2U] = (uint8_t)(value & 0xFFU);
    payload[(channel * 2U) + 1U] = (uint8_t)(value >> 8U);
  }
}

static uint8_t app_usb_unpack_analog(const uint8_t *payload, uint8_t payload_len, uint16_t *channels)
{
  if ((payload == NULL) || (channels == NULL) || (payload_len != PLC_RS485_AO_PAYLOAD_SIZE))
  {
    return 0U;
  }

  for (uint8_t channel = 0U; channel < PLC_RS485_CHANNEL_COUNT; channel++)
  {
    channels[channel] = ((uint16_t)payload[channel * 2U] |
                        ((uint16_t)payload[(channel * 2U) + 1U] << 8U)) &
                        PLC_RS485_ANALOG_MAX_14BIT;
  }

  return 1U;
}

#endif /* PLC_FIRMWARE_ROLE_DI_CARD */
