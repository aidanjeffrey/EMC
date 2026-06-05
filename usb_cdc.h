/**
  ******************************************************************************
  * @file           : usb_cdc.h
  * @brief          : Minimal USB CDC ACM virtual COM interface.
  ******************************************************************************
  */
#ifndef USB_CDC_H
#define USB_CDC_H

#include "app.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*usb_cdc_frame_handler_t)(const uint8_t *frame,
                                        uint32_t frame_len,
                                        uint8_t *response,
                                        uint32_t response_capacity,
                                        uint32_t *response_len);

app_status_t usb_cdc_init(usb_cdc_frame_handler_t frame_handler);
void usb_cdc_deinit(void);
uint8_t usb_cdc_is_configured(void);

#ifdef __cplusplus
}
#endif

#endif /* USB_CDC_H */
