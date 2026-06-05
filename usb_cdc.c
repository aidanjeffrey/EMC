/**
  ******************************************************************************
  * @file           : usb_cdc.c
  * @brief          : Minimal USB CDC ACM implementation over HAL2 PCD.
  ******************************************************************************
  */
#include "usb_cdc.h"
#include "mx_usb_drd_fs.h"
#include <string.h>

#define USB_CDC_EP0_MPS                 64U
#define USB_CDC_BULK_MPS                64U
#define USB_CDC_INTR_MPS                8U

#define USB_CDC_EP_DATA_OUT             0x01U
#define USB_CDC_EP_DATA_IN              0x81U
#define USB_CDC_EP_NOTIFY_IN            0x82U

#define USB_REQ_GET_STATUS              0x00U
#define USB_REQ_CLEAR_FEATURE           0x01U
#define USB_REQ_SET_ADDRESS             0x05U
#define USB_REQ_GET_DESCRIPTOR          0x06U
#define USB_REQ_GET_CONFIGURATION       0x08U
#define USB_REQ_SET_CONFIGURATION       0x09U

#define USB_DESC_TYPE_DEVICE            0x01U
#define USB_DESC_TYPE_CONFIGURATION     0x02U
#define USB_DESC_TYPE_STRING            0x03U
#define USB_DESC_TYPE_DEVICE_QUALIFIER  0x06U

#define CDC_REQ_SET_LINE_CODING         0x20U
#define CDC_REQ_GET_LINE_CODING         0x21U
#define CDC_REQ_SET_CONTROL_LINE_STATE  0x22U

#define REQ_TYPE_MASK                   0x60U
#define REQ_TYPE_STANDARD               0x00U
#define REQ_TYPE_CLASS                  0x20U

#define REQ_RECIPIENT_MASK              0x1FU
#define REQ_RECIPIENT_ENDPOINT          0x02U

#define USB_LANGID_EN_US                0x0409U

typedef struct
{
  uint8_t bm_request_type;
  uint8_t b_request;
  uint16_t w_value;
  uint16_t w_index;
  uint16_t w_length;
} usb_setup_packet_t;

static hal_pcd_handle_t *p_cdc_pcd;
static usb_cdc_frame_handler_t cdc_frame_handler;
static volatile uint8_t configured;
static volatile uint8_t ep0_in_busy;
static volatile uint8_t bulk_in_busy;
static uint8_t pending_address;
static uint8_t pending_address_valid;
static uint8_t configuration_value;
static uint8_t data_out_buffer[USB_CDC_BULK_MPS];
static uint8_t control_out_buffer[8];
static uint8_t ep0_tx_buffer[128];
static uint8_t bulk_tx_buffer[USB_CDC_BULK_MPS];
static const uint8_t line_coding[7] = {0x00U, 0xC2U, 0x01U, 0x00U, 0x00U, 0x00U, 0x08U};
static uint16_t ep0_tx_len;
static uint16_t ep0_tx_offset;
static uint8_t ep0_expect_status_in;

static const uint8_t device_descriptor[] =
{
  0x12U, USB_DESC_TYPE_DEVICE,
  0x00U, 0x02U,
  0xEFU, 0x02U, 0x01U,
  USB_CDC_EP0_MPS,
  0x09U, 0x12U,
  0x52U, 0xC5U,
  0x00U, 0x01U,
  0x01U, 0x02U, 0x03U,
  0x01U
};

static const uint8_t config_descriptor[] =
{
  0x09U, USB_DESC_TYPE_CONFIGURATION, 0x43U, 0x00U, 0x02U, 0x01U, 0x00U, 0x80U, 0x32U,
  0x08U, 0x0BU, 0x00U, 0x02U, 0x02U, 0x02U, 0x01U, 0x00U,
  0x09U, 0x04U, 0x00U, 0x00U, 0x01U, 0x02U, 0x02U, 0x01U, 0x00U,
  0x05U, 0x24U, 0x00U, 0x10U, 0x01U,
  0x05U, 0x24U, 0x01U, 0x00U, 0x01U,
  0x04U, 0x24U, 0x02U, 0x02U,
  0x05U, 0x24U, 0x06U, 0x00U, 0x01U,
  0x07U, 0x05U, USB_CDC_EP_NOTIFY_IN, 0x03U, USB_CDC_INTR_MPS, 0x00U, 0x10U,
  0x09U, 0x04U, 0x01U, 0x00U, 0x02U, 0x0AU, 0x00U, 0x00U, 0x00U,
  0x07U, 0x05U, USB_CDC_EP_DATA_OUT, 0x02U, USB_CDC_BULK_MPS, 0x00U, 0x00U,
  0x07U, 0x05U, USB_CDC_EP_DATA_IN, 0x02U, USB_CDC_BULK_MPS, 0x00U, 0x00U
};

static const uint8_t device_qualifier_descriptor[] =
{
  0x0AU, USB_DESC_TYPE_DEVICE_QUALIFIER, 0x00U, 0x02U, 0xEFU, 0x02U, 0x01U,
  USB_CDC_EP0_MPS, 0x01U, 0x00U
};

static const uint8_t lang_id_string[] = {0x04U, USB_DESC_TYPE_STRING, 0x09U, 0x04U};
static const uint8_t manufacturer_string[] =
{
  0x0CU, USB_DESC_TYPE_STRING, 'E', 0, 'M', 0, 'C', 0, ' ', 0, 'P', 0
};
static const uint8_t product_string[] =
{
  0x18U, USB_DESC_TYPE_STRING, 'E', 0, 'M', 0, 'C', 0, ' ', 0, 'P', 0,
  'L', 0, 'C', 0, ' ', 0, 'C', 0, 'P', 0, 'U', 0
};
static const uint8_t serial_string[] =
{
  0x12U, USB_DESC_TYPE_STRING, 'C', 0, '5', 0, '5', 0, '2', 0, '-', 0, '0', 0, '0', 0, '1', 0
};

static void usb_cdc_parse_setup(const uint32_t *raw_setup, usb_setup_packet_t *setup);
static void usb_cdc_handle_standard_request(hal_pcd_handle_t *hpcd, const usb_setup_packet_t *setup);
static void usb_cdc_handle_class_request(hal_pcd_handle_t *hpcd, const usb_setup_packet_t *setup);
static void usb_cdc_send_control(hal_pcd_handle_t *hpcd, const uint8_t *data, uint16_t len, uint16_t requested_len);
static void usb_cdc_send_zlp(hal_pcd_handle_t *hpcd);
static void usb_cdc_stall_ep0(hal_pcd_handle_t *hpcd);
static void usb_cdc_set_configuration(hal_pcd_handle_t *hpcd, uint8_t configuration);
static const uint8_t *usb_cdc_get_string_descriptor(uint8_t index, uint16_t *len);
static void usb_cdc_send_bulk_response(const uint8_t *response, uint32_t response_len);

app_status_t usb_cdc_init(usb_cdc_frame_handler_t frame_handler)
{
  cdc_frame_handler = frame_handler;
  configured = 0U;
  ep0_in_busy = 0U;
  bulk_in_busy = 0U;
  ep0_tx_len = 0U;
  ep0_tx_offset = 0U;
  ep0_expect_status_in = 0U;
  pending_address = 0U;
  pending_address_valid = 0U;
  configuration_value = 0U;

  p_cdc_pcd = mx_usb_drd_fs_device_init();
  if (p_cdc_pcd == NULL)
  {
    return EXEC_STATUS_ERROR;
  }

  HAL_PCD_PMAConfig(p_cdc_pcd, USB_CDC_EP_DATA_OUT, HAL_PCD_SNG_BUF, 0x80U);
  HAL_PCD_PMAConfig(p_cdc_pcd, USB_CDC_EP_DATA_IN, HAL_PCD_SNG_BUF, 0xC0U);
  HAL_PCD_PMAConfig(p_cdc_pcd, USB_CDC_EP_NOTIFY_IN, HAL_PCD_SNG_BUF, 0x100U);

  if (HAL_PCD_Start(p_cdc_pcd) != HAL_OK)
  {
    return EXEC_STATUS_ERROR;
  }

  return EXEC_STATUS_INIT_OK;
}

void usb_cdc_deinit(void)
{
  if (p_cdc_pcd != NULL)
  {
    (void)HAL_PCD_Stop(p_cdc_pcd);
    mx_usb_drd_fs_device_deinit();
  }
  p_cdc_pcd = NULL;
  configured = 0U;
}

uint8_t usb_cdc_is_configured(void)
{
  return configured;
}

void HAL_PCD_ResetCallback(hal_pcd_handle_t *hpcd)
{
  configured = 0U;
  ep0_in_busy = 0U;
  bulk_in_busy = 0U;
  pending_address = 0U;
  pending_address_valid = 0U;
  configuration_value = 0U;
  ep0_tx_len = 0U;
  ep0_tx_offset = 0U;
  ep0_expect_status_in = 0U;

  (void)HAL_PCD_OpenEndpoint(hpcd, 0x00U, USB_CDC_EP0_MPS, HAL_PCD_EP_TYPE_CTRL);
  (void)HAL_PCD_OpenEndpoint(hpcd, 0x80U, USB_CDC_EP0_MPS, HAL_PCD_EP_TYPE_CTRL);
}

void HAL_PCD_SetupStageCallback(hal_pcd_handle_t *hpcd)
{
  usb_setup_packet_t setup;

  usb_cdc_parse_setup(hpcd->setup, &setup);

  switch (setup.bm_request_type & REQ_TYPE_MASK)
  {
    case REQ_TYPE_STANDARD:
      usb_cdc_handle_standard_request(hpcd, &setup);
      break;

    case REQ_TYPE_CLASS:
      usb_cdc_handle_class_request(hpcd, &setup);
      break;

    default:
      usb_cdc_stall_ep0(hpcd);
      break;
  }
}

void HAL_PCD_DataOutStageCallback(hal_pcd_handle_t *hpcd, uint8_t ep_num)
{
  uint32_t rx_count;
  uint32_t response_len = 0U;

  if (ep_num == 0U)
  {
    if (ep0_expect_status_in != 0U)
    {
      ep0_expect_status_in = 0U;
      usb_cdc_send_zlp(hpcd);
    }
    return;
  }

  if ((ep_num == USB_CDC_EP_DATA_OUT) && (configured != 0U))
  {
    rx_count = HAL_PCD_EP_GetRxCount(hpcd, USB_CDC_EP_DATA_OUT);
    if ((rx_count > 0U) && (cdc_frame_handler != NULL))
    {
      cdc_frame_handler(data_out_buffer,
                        rx_count,
                        bulk_tx_buffer,
                        sizeof(bulk_tx_buffer),
                        &response_len);
      usb_cdc_send_bulk_response(bulk_tx_buffer, response_len);
    }
    (void)HAL_PCD_SetEndpointReceive(hpcd, USB_CDC_EP_DATA_OUT, data_out_buffer, sizeof(data_out_buffer));
  }
}

void HAL_PCD_DataInStageCallback(hal_pcd_handle_t *hpcd, uint8_t ep_num)
{
  if (ep_num == 0U)
  {
    if (ep0_tx_offset < ep0_tx_len)
    {
      uint16_t chunk_len = ep0_tx_len - ep0_tx_offset;
      if (chunk_len > USB_CDC_EP0_MPS)
      {
        chunk_len = USB_CDC_EP0_MPS;
      }
      (void)HAL_PCD_SetEndpointTransmit(hpcd, 0x80U, &ep0_tx_buffer[ep0_tx_offset], chunk_len);
      ep0_tx_offset = (uint16_t)(ep0_tx_offset + chunk_len);
      return;
    }

    ep0_in_busy = 0U;
    if (pending_address_valid != 0U)
    {
      (void)HAL_PCD_SetDeviceAddress(hpcd, pending_address);
      pending_address = 0U;
      pending_address_valid = 0U;
    }
    return;
  }

  if (ep_num == (USB_CDC_EP_DATA_IN & HAL_PCD_EP_ADDR_MSK))
  {
    bulk_in_busy = 0U;
  }
}

static void usb_cdc_parse_setup(const uint32_t *raw_setup, usb_setup_packet_t *setup)
{
  const uint8_t *data = (const uint8_t *)raw_setup;

  setup->bm_request_type = data[0];
  setup->b_request = data[1];
  setup->w_value = (uint16_t)data[2] | ((uint16_t)data[3] << 8U);
  setup->w_index = (uint16_t)data[4] | ((uint16_t)data[5] << 8U);
  setup->w_length = (uint16_t)data[6] | ((uint16_t)data[7] << 8U);
}

static void usb_cdc_handle_standard_request(hal_pcd_handle_t *hpcd, const usb_setup_packet_t *setup)
{
  uint8_t descriptor_type;
  uint8_t descriptor_index;
  uint16_t descriptor_len;
  const uint8_t *descriptor = NULL;
  uint8_t status[2] = {0U, 0U};

  switch (setup->b_request)
  {
    case USB_REQ_GET_DESCRIPTOR:
      descriptor_type = (uint8_t)(setup->w_value >> 8U);
      descriptor_index = (uint8_t)(setup->w_value & 0xFFU);
      switch (descriptor_type)
      {
        case USB_DESC_TYPE_DEVICE:
          descriptor = device_descriptor;
          descriptor_len = sizeof(device_descriptor);
          break;
        case USB_DESC_TYPE_CONFIGURATION:
          descriptor = config_descriptor;
          descriptor_len = sizeof(config_descriptor);
          break;
        case USB_DESC_TYPE_STRING:
          descriptor = usb_cdc_get_string_descriptor(descriptor_index, &descriptor_len);
          break;
        case USB_DESC_TYPE_DEVICE_QUALIFIER:
          descriptor = device_qualifier_descriptor;
          descriptor_len = sizeof(device_qualifier_descriptor);
          break;
        default:
          usb_cdc_stall_ep0(hpcd);
          return;
      }

      if (descriptor == NULL)
      {
        usb_cdc_stall_ep0(hpcd);
      }
      else
      {
        usb_cdc_send_control(hpcd, descriptor, descriptor_len, setup->w_length);
      }
      break;

    case USB_REQ_SET_ADDRESS:
      pending_address = (uint8_t)(setup->w_value & 0x7FU);
      pending_address_valid = 1U;
      usb_cdc_send_zlp(hpcd);
      break;

    case USB_REQ_SET_CONFIGURATION:
      usb_cdc_set_configuration(hpcd, (uint8_t)(setup->w_value & 0xFFU));
      usb_cdc_send_zlp(hpcd);
      break;

    case USB_REQ_GET_CONFIGURATION:
      usb_cdc_send_control(hpcd, &configuration_value, sizeof(configuration_value), setup->w_length);
      break;

    case USB_REQ_GET_STATUS:
      usb_cdc_send_control(hpcd, status, sizeof(status), setup->w_length);
      break;

    case USB_REQ_CLEAR_FEATURE:
      if ((setup->bm_request_type & REQ_RECIPIENT_MASK) == REQ_RECIPIENT_ENDPOINT)
      {
        (void)HAL_PCD_ClearEndpointStall(hpcd, (uint8_t)(setup->w_index & 0xFFU));
      }
      usb_cdc_send_zlp(hpcd);
      break;

    default:
      usb_cdc_stall_ep0(hpcd);
      break;
  }
}

static void usb_cdc_handle_class_request(hal_pcd_handle_t *hpcd, const usb_setup_packet_t *setup)
{
  switch (setup->b_request)
  {
    case CDC_REQ_GET_LINE_CODING:
      usb_cdc_send_control(hpcd, line_coding, sizeof(line_coding), setup->w_length);
      break;

    case CDC_REQ_SET_LINE_CODING:
      ep0_expect_status_in = 1U;
      (void)HAL_PCD_SetEndpointReceive(hpcd, 0x00U, control_out_buffer, sizeof(line_coding));
      break;

    case CDC_REQ_SET_CONTROL_LINE_STATE:
      usb_cdc_send_zlp(hpcd);
      break;

    default:
      usb_cdc_stall_ep0(hpcd);
      break;
  }
}

static void usb_cdc_send_control(hal_pcd_handle_t *hpcd, const uint8_t *data, uint16_t len, uint16_t requested_len)
{
  uint16_t tx_len = len;

  if (tx_len > requested_len)
  {
    tx_len = requested_len;
  }
  if (tx_len > (uint16_t)sizeof(ep0_tx_buffer))
  {
    tx_len = (uint16_t)sizeof(ep0_tx_buffer);
  }

  memcpy(ep0_tx_buffer, data, tx_len);
  ep0_tx_len = tx_len;
  ep0_tx_offset = tx_len;
  if (tx_len > USB_CDC_EP0_MPS)
  {
    ep0_tx_offset = USB_CDC_EP0_MPS;
    tx_len = USB_CDC_EP0_MPS;
  }
  ep0_in_busy = 1U;
  (void)HAL_PCD_SetEndpointTransmit(hpcd, 0x80U, ep0_tx_buffer, tx_len);
}

static void usb_cdc_send_zlp(hal_pcd_handle_t *hpcd)
{
  ep0_tx_len = 0U;
  ep0_tx_offset = 0U;
  ep0_in_busy = 1U;
  (void)HAL_PCD_SetEndpointTransmit(hpcd, 0x80U, ep0_tx_buffer, 0U);
}

static void usb_cdc_stall_ep0(hal_pcd_handle_t *hpcd)
{
  (void)HAL_PCD_SetEndpointStall(hpcd, 0x00U);
  (void)HAL_PCD_SetEndpointStall(hpcd, 0x80U);
}

static void usb_cdc_set_configuration(hal_pcd_handle_t *hpcd, uint8_t configuration)
{
  if (configuration == 0U)
  {
    configured = 0U;
    configuration_value = 0U;
    return;
  }

  configuration_value = configuration;
  configured = 1U;

  (void)HAL_PCD_OpenEndpoint(hpcd, USB_CDC_EP_DATA_OUT, USB_CDC_BULK_MPS, HAL_PCD_EP_TYPE_BULK);
  (void)HAL_PCD_OpenEndpoint(hpcd, USB_CDC_EP_DATA_IN, USB_CDC_BULK_MPS, HAL_PCD_EP_TYPE_BULK);
  (void)HAL_PCD_OpenEndpoint(hpcd, USB_CDC_EP_NOTIFY_IN, USB_CDC_INTR_MPS, HAL_PCD_EP_TYPE_INTR);
  (void)HAL_PCD_SetEndpointReceive(hpcd, USB_CDC_EP_DATA_OUT, data_out_buffer, sizeof(data_out_buffer));
}

static const uint8_t *usb_cdc_get_string_descriptor(uint8_t index, uint16_t *len)
{
  const uint8_t *descriptor = NULL;

  switch (index)
  {
    case 0U:
      descriptor = lang_id_string;
      break;
    case 1U:
      descriptor = manufacturer_string;
      break;
    case 2U:
      descriptor = product_string;
      break;
    case 3U:
      descriptor = serial_string;
      break;
    default:
      descriptor = NULL;
      break;
  }

  if (descriptor != NULL)
  {
    *len = descriptor[0];
  }
  return descriptor;
}

static void usb_cdc_send_bulk_response(const uint8_t *response, uint32_t response_len)
{
  if ((configured == 0U) || (p_cdc_pcd == NULL) || (bulk_in_busy != 0U) || (response_len == 0U))
  {
    return;
  }

  if (response_len > USB_CDC_BULK_MPS)
  {
    response_len = USB_CDC_BULK_MPS;
  }

  bulk_in_busy = 1U;
  (void)HAL_PCD_SetEndpointTransmit(p_cdc_pcd, USB_CDC_EP_DATA_IN, (uint8_t *)response, response_len);
}
