"""PC-side helper for the EMC PLC IO-card serial protocol."""

from __future__ import annotations

import threading
from dataclasses import dataclass
from typing import Iterable, Sequence

import serial


SOF = 0xA5
MAX_PAYLOAD_SIZE = 32
CHANNEL_COUNT = 8
ANALOG_MAX_14BIT = 0x3FFF

CMD_GET_ID = 0x01
CMD_READ_DI = 0x10
CMD_WRITE_DO = 0x11
CMD_READ_AI = 0x12
CMD_WRITE_AO = 0x13

CAP_DI = 0x01
CAP_DO = 0x02
CAP_AI = 0x04
CAP_AO = 0x08

CARD_TYPES = {
    0x00: "Unknown",
    0x01: "DI",
    0x02: "DO",
    0x03: "AI",
    0x04: "AO",
}


class PlcProtocolError(Exception):
    """Raised when the PLC serial protocol cannot complete an exchange."""


@dataclass(frozen=True)
class CardIdentity:
    protocol_version: int
    card_type: int
    firmware_major: int
    firmware_minor: int
    hardware_revision: int
    channel_count: int
    capability_flags: int
    input_payload_size: int
    output_payload_size: int
    analog_resolution_bits: int

    @property
    def card_type_name(self) -> str:
        return CARD_TYPES.get(self.card_type, f"0x{self.card_type:02X}")

    @property
    def capabilities(self) -> str:
        names: list[str] = []
        if self.capability_flags & CAP_DI:
            names.append("DI")
        if self.capability_flags & CAP_DO:
            names.append("DO")
        if self.capability_flags & CAP_AI:
            names.append("AI")
        if self.capability_flags & CAP_AO:
            names.append("AO")
        return ", ".join(names) if names else "None"


def crc16(data: bytes) -> int:
    crc = 0xFFFF
    for value in data:
        crc ^= value
        for _ in range(8):
            if crc & 0x0001:
                crc = (crc >> 1) ^ 0xA001
            else:
                crc >>= 1
            crc &= 0xFFFF
    return crc


def build_frame(address: int, command: int, payload: bytes = b"") -> bytes:
    if not 0 <= address <= 0xFF:
        raise ValueError("address must fit in one byte")
    if not 0 <= command <= 0xFF:
        raise ValueError("command must fit in one byte")
    if len(payload) > MAX_PAYLOAD_SIZE:
        raise ValueError(f"payload too large: {len(payload)} bytes")

    header = bytes((SOF, address, command, len(payload))) + payload
    frame_crc = crc16(header)
    return header + bytes((frame_crc & 0xFF, frame_crc >> 8))


def parse_frame(frame: bytes, expected_address: int, expected_command: int) -> bytes:
    if len(frame) < 6:
        raise PlcProtocolError("response frame is too short")
    if frame[0] != SOF:
        raise PlcProtocolError(f"bad start byte 0x{frame[0]:02X}")
    if frame[1] != expected_address:
        raise PlcProtocolError(f"unexpected address {frame[1]}, expected {expected_address}")
    if frame[2] != expected_command:
        raise PlcProtocolError(f"unexpected command 0x{frame[2]:02X}")

    payload_len = frame[3]
    if payload_len > MAX_PAYLOAD_SIZE:
        raise PlcProtocolError(f"payload length {payload_len} exceeds maximum")

    expected_len = 4 + payload_len + 2
    if len(frame) != expected_len:
        raise PlcProtocolError(f"response length {len(frame)} does not match {expected_len}")

    received_crc = frame[-2] | (frame[-1] << 8)
    calculated_crc = crc16(frame[:-2])
    if received_crc != calculated_crc:
        raise PlcProtocolError(
            f"bad CRC 0x{received_crc:04X}, expected 0x{calculated_crc:04X}"
        )

    return frame[4 : 4 + payload_len]


def pack_analog(values: Sequence[int]) -> bytes:
    if len(values) != CHANNEL_COUNT:
        raise ValueError(f"expected {CHANNEL_COUNT} analog channels")

    payload = bytearray()
    for value in values:
        value &= ANALOG_MAX_14BIT
        payload.extend((value & 0xFF, value >> 8))
    return bytes(payload)


def unpack_analog(payload: bytes) -> list[int]:
    if len(payload) != CHANNEL_COUNT * 2:
        raise PlcProtocolError(f"expected {CHANNEL_COUNT * 2} analog bytes, got {len(payload)}")

    values: list[int] = []
    for channel in range(CHANNEL_COUNT):
        lo = payload[channel * 2]
        hi = payload[channel * 2 + 1]
        values.append((lo | (hi << 8)) & ANALOG_MAX_14BIT)
    return values


def bits_to_list(bits: int) -> list[bool]:
    return [(bits & (1 << channel)) != 0 for channel in range(CHANNEL_COUNT)]


def list_to_bits(values: Iterable[bool]) -> int:
    bits = 0
    for channel, value in enumerate(values):
        if channel >= CHANNEL_COUNT:
            break
        if value:
            bits |= 1 << channel
    return bits


class PlcSerialClient:
    """Serial client for the PLC frame protocol.

    A lock serializes bus exchanges so the client can be shared between the
    GUI's one-shot command threads and the program scan-loop thread without
    interleaving request/response pairs on the wire.
    """

    def __init__(self, port: str, baudrate: int = 115200, timeout_s: float = 0.5):
        self._lock = threading.Lock()
        self.serial = serial.Serial(port=port, baudrate=baudrate, timeout=timeout_s)

    def close(self) -> None:
        with self._lock:
            self.serial.close()

    def exchange(self, address: int, command: int, payload: bytes = b"") -> bytes:
        with self._lock:
            return self._exchange_locked(address, command, payload)

    def _exchange_locked(self, address: int, command: int, payload: bytes) -> bytes:
        self.serial.reset_input_buffer()
        self.serial.write(build_frame(address, command, payload))
        self.serial.flush()

        header = self._read_header()
        payload_len = header[3]
        if payload_len > MAX_PAYLOAD_SIZE:
            raise PlcProtocolError(f"payload length {payload_len} exceeds maximum")

        rest = self.serial.read(payload_len + 2)
        if len(rest) != payload_len + 2:
            raise PlcProtocolError("timed out waiting for response payload")

        return parse_frame(header + rest, address, command)

    def get_identity(self, address: int) -> CardIdentity:
        payload = self.exchange(address, CMD_GET_ID)
        if len(payload) != 10:
            raise PlcProtocolError(f"identity payload should be 10 bytes, got {len(payload)}")
        return CardIdentity(*payload)

    def read_di(self, address: int) -> int:
        payload = self.exchange(address, CMD_READ_DI)
        if len(payload) != 1:
            raise PlcProtocolError(f"DI payload should be 1 byte, got {len(payload)}")
        return payload[0]

    def write_do(self, address: int, bits: int) -> int:
        payload = self.exchange(address, CMD_WRITE_DO, bytes((bits & 0xFF,)))
        if len(payload) != 1:
            raise PlcProtocolError(f"DO payload should be 1 byte, got {len(payload)}")
        return payload[0]

    def read_ai(self, address: int) -> list[int]:
        return unpack_analog(self.exchange(address, CMD_READ_AI))

    def write_ao(self, address: int, values: Sequence[int]) -> list[int]:
        return unpack_analog(self.exchange(address, CMD_WRITE_AO, pack_analog(values)))

    def _read_header(self) -> bytes:
        while True:
            first = self.serial.read(1)
            if not first:
                raise PlcProtocolError("timed out waiting for response")
            if first[0] == SOF:
                break

        rest = self.serial.read(3)
        if len(rest) != 3:
            raise PlcProtocolError("timed out waiting for response header")
        return first + rest
