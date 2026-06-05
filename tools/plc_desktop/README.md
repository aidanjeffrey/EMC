# EMC PLC Desktop Interface

Small Python desktop utility for bench access to the EMC PLC serial protocol.

The tool connects to a COM port and can:

- detect an addressed IO node with `GET_ID`
- read 8 digital inputs
- write 8 digital outputs
- read 8 analog inputs
- write 8 analog outputs
- run a simple text-based control program in a live scan loop

## Current Hardware Assumption

The firmware repository currently contains USB peripheral/HAL setup, but it does not yet contain a USB CDC virtual-COM class endpoint. For immediate testing, connect through a USB-to-UART adapter or ST-Link virtual COM port to the same UART pins used by the bench protocol:

| Signal | STM32C5 Pin |
| --- | --- |
| UART TX | PA2 |
| UART RX | PA3 |
| GND | GND |

The CPU firmware now exposes a USB CDC virtual COM port when built in the CPU role. Use address `0` to talk to the CPU over USB. Address `1` and above are for direct IO-node access when connected to the IO-card UART bus.

## Install

From this folder:

```powershell
python -m venv .venv
.\.venv\Scripts\Activate.ps1
python -m pip install -r requirements.txt
```

## Run

```powershell
python plc_desktop.py
```

Select the COM port, leave the baud rate at `115200`, set the address, and press **Connect**. Use address `0` for the CPU USB port.

## Text Programming Mode

The `Program` tab adds a simple text-based control interface. It is intentionally small and direct:

- assign `DO0..DO7` and `AO0..AO7`
- read `DI0..DI7` and `AI0..AI7`
- use `and`, `or`, `not`, comparisons, arithmetic, and `min()`, `max()`, `abs()`, `clamp()`
- validate the program before starting
- run a configurable scan loop that reads inputs and writes outputs continuously

Example:

```text
DO0 = DI0
DO1 = DI1 and not DI0
AO0 = AI0
AO1 = clamp(AI1 + 500, 0, 16383)
```

Current limitation: this first version executes the text program on the desktop app and drives the PLC IO over the existing serial protocol. It does not yet upload persistent user logic into the STM32 CPU firmware.

## Protocol

This utility uses the same frame format as `plc_rs485.c`:

```text
0xA5, address, command, payload_length, payload..., crc_lo, crc_hi
```

CRC is Modbus-style CRC16 with initial value `0xFFFF` and polynomial `0xA001`.
