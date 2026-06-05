# EMC STM32C5 PLC CPU Firmware

Firmware project for an STM32C552KEU6-based PLC CPU board. The CPU communicates with IO cards over a UART-framed bus. During bench testing this can run as plain 3.3 V TTL UART; for the final hardware it can run over RS485 using USART2 hardware driver-enable mode.

## Project Status

This is an early firmware base. The current application initializes the STM32C5 HAL2 system, configures GPIO, initializes USART2, and periodically polls IO card address `1` for input data.

## Toolchain

- STM32CubeMX2 / HAL2 generated project
- STM32C5xx HAL Drivers `2.0.0`
- CMake + Ninja
- GCC toolchain selected by `cmake/GCC.14.3.1.cmake`

## Build

From the project root:

```powershell
cmake --build --preset debug_GCC_STM32C552KEU6
```

The output ELF is generated at:

```text
build/debug_GCC_STM32C552KEU6/EMC_V0.elf
```

## Communication Mode

The compile definition `PLC_USE_RS485_DRIVER_ENABLE` selects the USART2 physical-layer mode:

| Value | Mode | Pins |
| --- | --- | --- |
| `0` | Bench test plain 3.3 V TTL UART | PA2 TX, PA3 RX |
| `1` | Hardware RS485 driver-enable mode | PA2 TX, PA3 RX, PA1 DE |

The current project default is:

```cmake
PLC_USE_RS485_DRIVER_ENABLE=0
```

Use this default when connecting directly to simple test boards without RS485 transceivers.

## HAL2 Notes

This project uses STM32 HAL2, not the older HAL1 API style. Important differences:

- Use `stm32_hal.h` as the common HAL entry point.
- Handles use HAL2 types such as `hal_uart_handle_t`.
- UART setup is split between `HAL_UART_Init()` and `HAL_UART_SetConfig()`.
- RS485 mode uses `HAL_UART_SetConfigRS485Mode()` and `HAL_UART_EnableRS485Mode()`.
- Receive-to-idle uses `HAL_UART_ReceiveToIdle_IT()`, not `HAL_UARTEx_ReceiveToIdle_IT()`.
- UART transfer sizes are byte counts.

## Bench UART Hardware

For simple non-RS485 boards, connect one board directly:

| STM32C5 CPU | Test Board |
| --- | --- |
| PA2 / USART2_TX | RX |
| PA3 / USART2_RX | TX |
| GND | GND |

Only connect boards that use 3.3 V UART logic. Do not connect a 5 V UART signal directly to the STM32C5.

This direct UART setup is point-to-point. It is useful for firmware and protocol testing, but it does not test RS485 multidrop electrical behavior.

## RS485 Hardware

When `PLC_USE_RS485_DRIVER_ENABLE=1`, USART2 uses hardware RS485 mode:

| Signal | STM32 Pin | Purpose |
| --- | --- | --- |
| USART2_TX | PA2 | RS485 transceiver DI |
| USART2_RX | PA3 | RS485 transceiver RO |
| USART2_RTS/DE | PA1 | RS485 transceiver DE |

The USART2 configuration assumes the RS485 transceiver driver-enable pin is active high.

For a typical half-duplex RS485 transceiver, connect PA1 to DE. If the transceiver has a separate `/RE` pin, either tie `/RE` low for always-enabled receive or control it with suitable glue logic depending on the hardware design.

## Current RS485 Frame

The CPU is currently implemented as the bus master. IO cards should only reply after a valid request addressed to them.

Frame layout:

| Byte(s) | Field |
| --- | --- |
| `0` | Start of frame, `0xA5` |
| `1` | Card address |
| `2` | Command |
| `3` | Payload length |
| `4..n` | Payload bytes |
| last 2 | CRC16, little endian |

CRC is Modbus-style CRC16:

- Initial value: `0xFFFF`
- Polynomial: `0xA001`
- Transmitted little endian, low byte first

Current command IDs:

| Command | Value | Direction |
| --- | --- | --- |
| `PLC_RS485_CMD_READ_INPUTS` | `0x01` | CPU requests input image from IO card |
| `PLC_RS485_CMD_WRITE_OUTPUTS` | `0x02` | CPU writes output image to IO card |
| `PLC_RS485_CMD_GET_ID` | `0x03` | CPU requests card identity/version |

## Source Layout

| Path | Purpose |
| --- | --- |
| `main.c` | Firmware entry point |
| `app.c`, `app.h` | PLC application loop |
| `plc_rs485.c`, `plc_rs485.h` | RS485 protocol/transport layer |
| `generated/hal/` | STM32CubeMX2 generated HAL2 peripheral code |
| `stm32c5xx_drivers/` | STM32C5 HAL2 and LL drivers |
| `user_modifiable/Device/STM32C552KEU6/` | Startup, linker, and system files |

## Current Application Behavior

The application performs this loop:

1. Send `READ_INPUTS` to card address `1`.
2. Wait for a receive-to-idle response.
3. Validate address, command, length, and CRC.
4. Store the returned input payload in `input_image`.
5. Wait `100 ms`.

No LED or GPIO status indication is currently driven by the application.

## Next Firmware Tasks

- Define the final IO card memory map.
- Add card discovery and identity handling.
- Add output-write command support in the application loop.
- Add diagnostics counters for timeout, CRC error, framing error, and no-response cases.
- Enable HAL2 UART last-error reporting if detailed UART fault handling is needed.
- Decide whether the protocol should remain custom or use Modbus RTU for interoperability.
