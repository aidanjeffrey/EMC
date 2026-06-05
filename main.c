/**
  ******************************************************************************
  * file           : main.c
  * brief          : Main program body
  *                  PLC CPU board entry point.
  ******************************************************************************
  *
  * Copyright (c) 2025 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "stm32c552xx.h"


/**
  * brief:  The application entry point.
  * retval: none but we specify int to comply with C99 standard
  */
int main(void)
{
  if (mx_system_init() != SYSTEM_OK)
  {
    while (1)
    {
    }
  }

  if (mx_gpio_default_init() != SYSTEM_OK)
  {
    while (1)
    {
    }
  }

  if (app_init() != EXEC_STATUS_INIT_OK)
  {
    while (1)
    {
      HAL_Delay(1000);
    }
  }

  while (1)
  {
    (void)app_process();
  }
}
