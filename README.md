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

## Firmware Role

The project can build either the PLC CPU master firmware or a simple 8-channel DI card responder.

| Definition | Value | Meaning |
| --- | --- | --- |
| `PLC_FIRMWARE_ROLE_DI_CARD` | `0` | PLC CPU master firmware |
| `PLC_FIRMWARE_ROLE_DI_CARD` | `1` | 8-channel DI card firmware |
| `PLC_CARD_ADDRESS` | `1..255` | IO card address, default `1` |

Build CPU firmware:

```powershell
cmake --preset debug_GCC_STM32C552KEU6 -DPLC_FIRMWARE_ROLE_DI_CARD=0 -DPLC_CARD_ADDRESS=1
cmake --build --preset debug_GCC_STM32C552KEU6
```

Build DI card firmware:

```powershell
cmake --preset debug_GCC_STM32C552KEU6 -DPLC_FIRMWARE_ROLE_DI_CARD=1 -DPLC_CARD_ADDRESS=1
cmake --build --preset debug_GCC_STM32C552KEU6
```

The default communication mode remains plain UART test mode unless `PLC_USE_RS485_DRIVER_ENABLE=1` is also supplied.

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

## Desktop Programming Interface

A simple Python desktop utility is available in:

```text
tools/plc_desktop/
```

It connects to a COM port and can get IO-node identity, read DI/AI process images, write DO/AO process images, and run a simple text-based live control program using the same frame protocol as the firmware.

Install and run it with:

```powershell
cd tools/plc_desktop
python -m venv .venv
.\.venv\Scripts\Activate.ps1
python -m pip install -r requirements.txt
python plc_desktop.py
```

The desktop tool now includes a `Program` tab for text-based control logic. You can write expressions such as `DO0 = DI0` or `AO0 = clamp(AI0 + 500, 0, 16383)` and run them in a cyclic scan loop from the PC.

When the firmware is built in the CPU role, the board exposes a USB CDC ACM virtual COM port named `EMC PLC CPU`. Use address `0` in the desktop utility to talk to the CPU over USB. Addresses `1..255` remain IO-card addresses for the UART/RS485 bus.

The CPU USB endpoint currently supports:

| Command | Behavior |
| --- | --- |
| `GET_ID` | Returns CPU identity/capability information |
| `READ_DI` | Returns the last DI process image read from the IO card |
| `WRITE_DO` | Updates the CPU DO process image written to the IO card |
| `READ_AI` | Returns the last AI process image read from the IO card |
| `WRITE_AO` | Updates the CPU AO process image written to the IO card |

Current limitation of the programming mode: the text program executes in the desktop tool and drives IO over serial; it is not yet compiled into or stored on the STM32 CPU itself.

## DI Card Firmware

When `PLC_FIRMWARE_ROLE_DI_CARD=1`, the firmware behaves as an IO card at `PLC_CARD_ADDRESS`.

Supported commands:

| Command | Behavior |
| --- | --- |
| `GET_ID` | Returns DI card identity |
| `READ_DI` | Returns current 8-bit digital input image |

The DI input map is:

| Channel | STM32 Pin |
| --- | --- |
| `0` | PB0 |
| `1` | PB1 |
| `2` | PB2 |
| `3` | PB3 |
| `4` | PB4 |
| `5` | PB5 |
| `6` | PB6 |
| `7` | PB7 |

The DI firmware configures PB0-PB7 as input pins with pulldowns. Bit `0` in the `READ_DI` response is channel `0`; bit `7` is channel `7`.

## RS485 Hardware

When `PLC_USE_RS485_DRIVER_ENABLE=1`, USART2 uses hardware RS485 mode:

| Signal | STM32 Pin | Purpose |
| --- | --- | --- |
| USART2_TX | PA2 | RS485 transceiver DI |
| USART2_RX | PA3 | RS485 transceiver RO |
| USART2_RTS/DE | PA1 | RS485 transceiver DE |

The USART2 configuration assumes the RS485 transceiver driver-enable pin is active high.

For a typical half-duplex RS485 transceiver, connect PA1 to DE. If the transceiver has a separate `/RE` pin, either tie `/RE` low for always-enabled receive or control it with suitable glue logic depending on the hardware design.

## Protocol Direction

The firmware currently uses a small custom PLC frame instead of Modbus RTU. This keeps the first IO-card implementation compact and makes the cyclic process image explicit. Modbus RTU can still be added later if third-party interoperability becomes a requirement.

## Current Bus Frame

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
| `PLC_RS485_CMD_GET_ID` | `0x01` | CPU requests card identity/version |
| `PLC_RS485_CMD_READ_DI` | `0x10` | CPU requests 8 digital input bits |
| `PLC_RS485_CMD_WRITE_DO` | `0x11` | CPU writes 8 digital output bits |
| `PLC_RS485_CMD_READ_AI` | `0x12` | CPU requests 8 analog input channels |
| `PLC_RS485_CMD_WRITE_AO` | `0x13` | CPU writes 8 analog output channels |

## IO Card Model

Each IO card has 8 channels. The first supported card classes are:

| Card Type | Value | Capability |
| --- | --- | --- |
| `DI` | `0x01` | 8 digital inputs |
| `DO` | `0x02` | 8 digital outputs |
| `AI` | `0x03` | 8 analog inputs |
| `AO` | `0x04` | 8 analog outputs |

Capability flags:

| Flag | Value |
| --- | --- |
| `DI` | `0x01` |
| `DO` | `0x02` |
| `AI` | `0x04` |
| `AO` | `0x08` |

The analog format is 14-bit unsigned. Each analog channel is transported as a little-endian `uint16_t`; bits `13:0` contain the value and bits `15:14` are reserved as zero on transmit and ignored on receive.

## Identity Response

`GET_ID` returns 10 bytes:

| Byte | Field |
| --- | --- |
| `0` | Protocol version, currently `1` |
| `1` | Card type |
| `2` | Firmware major |
| `3` | Firmware minor |
| `4` | Hardware revision |
| `5` | Channel count, currently `8` |
| `6` | Capability flags |
| `7` | Input payload size |
| `8` | Output payload size |
| `9` | Analog resolution bits, currently `14` for AI/AO |

## Process Image Payloads

| Command | Payload Size | Payload |
| --- | ---: | --- |
| `READ_DI` response | 1 byte | bit 0 = channel 0, bit 7 = channel 7 |
| `WRITE_DO` request/response | 1 byte | bit 0 = channel 0, bit 7 = channel 7 |
| `READ_AI` response | 16 bytes | 8 little-endian 14-bit values |
| `WRITE_AO` request/response | 16 bytes | 8 little-endian 14-bit values |

For write commands, the IO card should echo the accepted process image in its response. This lets the CPU confirm that the card accepted the requested output state.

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

1. Discover card address `1` using `GET_ID`.
2. Validate protocol version and 8-channel card model.
3. If the card supports outputs, write DO and/or AO process images.
4. If the card supports inputs, read DI and/or AI process images.
5. Wait `100 ms`.
6. If an exchange fails, mark the card offline and return to discovery.

No LED or GPIO status indication is currently driven by the application.

## Diagnostics

The transport tracks counters for:

- transmitted frames
- received frames
- successful exchanges
- timeout errors
- no-response errors
- bad frame errors
- bad CRC errors
- unexpected response errors
- UART errors
- bad argument errors

HAL2 UART last-error reporting is enabled with `USE_HAL_UART_GET_LAST_ERRORS=1`, and the last UART error code is stored in the RS485 diagnostics snapshot.

## Next Firmware Tasks

- Add real application logic to update the DO/AO output images.
- Add a card simulator or IO-card firmware using the same frame definitions.
- Add a debug command or telemetry view for diagnostics counters.
- Add card discovery across a configurable address range.
- Add protocol revision handling when the first IO-card firmware is stable.
