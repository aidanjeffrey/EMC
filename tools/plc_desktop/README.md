# EMC PLC Desktop Interface

Small Python desktop utility for bench access to the EMC PLC serial protocol.

The tool connects to a COM port and can:

- detect an addressed IO node with `GET_ID`
- read 8 digital inputs
- write 8 digital outputs
- read 8 analog inputs
- write 8 analog outputs

## Current Hardware Assumption

The firmware repository currently contains USB peripheral/HAL setup, but it does not yet contain a USB CDC virtual-COM class endpoint. For immediate testing, connect through a USB-to-UART adapter or ST-Link virtual COM port to the same UART pins used by the bench protocol:

| Signal | STM32C5 Pin |
| --- | --- |
| UART TX | PA2 |
| UART RX | PA3 |
| GND | GND |

When a USB CDC firmware bridge is added later, this same desktop utility should work against the CPU's USB virtual COM port.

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

Select the COM port, leave the baud rate at `115200`, set the IO node address, and press **Connect**.

## Protocol

This utility uses the same frame format as `plc_rs485.c`:

```text
0xA5, address, command, payload_length, payload..., crc_lo, crc_hi
```

CRC is Modbus-style CRC16 with initial value `0xFFFF` and polynomial `0xA001`.
