"""The byte stream of the diagnostic port (TCP 8888), plain or encrypted.

Wire format of a keyed unit: docs/indepth/diag_encryption_spec.md. Plain sniffing needs the standard library only; an
encrypted session takes its Noise handshake from ``aioesphomeapi``, imported only when a key is given.
"""

import importlib
import socket
from typing import Any, Optional

PROLOGUE = b"OpenHVACDiag\x00\x01"
FRAME_INDICATOR = 0x01
HEADER_SIZE = 3
STATUS_OK = 0x00
STATUS_REJECT = 0x01
MAX_PLAINTEXT_TO_DEVICE = 32
DEFAULT_KEY_ENV = "OPENHVAC_NOISE_PSK"
ENCRYPTION_REQUIRED = "Encryption required"


class DiagLinkError(Exception):
    """The session cannot be used; the message says why. It never contains the key."""


def load_handshake_class() -> Any:
    """``aioesphomeapi.noise.NoiseHandshake``."""
    try:
        return importlib.import_module("aioesphomeapi.noise").NoiseHandshake
    except (ImportError, AttributeError) as err:
        raise DiagLinkError(
            "Encrypted diagnostics need the 'aioesphomeapi' package (46.0.0 or newer): python -m pip install aioesphomeapi"
        ) from err


def frame(payload: bytes) -> bytes:
    return bytes([FRAME_INDICATOR]) + len(payload).to_bytes(2, "big") + payload


def split_frame(buffer: bytearray) -> Optional[bytes]:
    """Removes and returns the first complete frame's payload from ``buffer``; None until it is complete."""
    if buffer and buffer[0] != FRAME_INDICATOR:
        raise DiagLinkError("The device sent an invalid frame")
    if len(buffer) < HEADER_SIZE:
        return None
    end = HEADER_SIZE + int.from_bytes(buffer[1:HEADER_SIZE], "big")
    if len(buffer) < end:
        return None
    payload = bytes(buffer[HEADER_SIZE:end])
    del buffer[:end]
    return payload


def reject_reason(data: bytes) -> Optional[str]:
    """The reason, if ``data`` starts with a reject frame (what a keyed unit sends a plain client)."""
    if len(data) < HEADER_SIZE + 1 or data[0] != FRAME_INDICATOR or data[HEADER_SIZE] != STATUS_REJECT:
        return None
    end = HEADER_SIZE + int.from_bytes(data[1:HEADER_SIZE], "big")
    return data[HEADER_SIZE + 1 : end].decode("utf-8", "replace")


class PlainLink:
    """An unkeyed unit: bytes as they come."""

    encrypted = False

    def __init__(self, sock: socket.socket, key_env: str = DEFAULT_KEY_ENV) -> None:
        self._sock = sock
        self._key_env = key_env
        self._first = True

    def open(self) -> None:
        pass

    def read(self) -> Optional[bytes]:
        """The next bytes, None when the device closed. Raises ``socket.timeout`` when nothing arrived."""
        chunk = self._sock.recv(4096)
        if not chunk:
            return None
        if self._first:
            self._first = False
            reason = reject_reason(chunk)
            if reason is not None:
                hint = f": set {self._key_env} to the device's API key" if reason == ENCRYPTION_REQUIRED else ""
                raise DiagLinkError(f"The device refused the connection ({reason}){hint}")
        return chunk

    def send(self, data: bytes) -> None:
        self._sock.sendall(data)


class NoiseLink:
    """A keyed unit. Never falls back to plain."""

    encrypted = True

    def __init__(self, sock: socket.socket, psk: str, handshake_class: Any) -> None:
        self._sock = sock
        self._buffer = bytearray()
        try:
            self._handshake = handshake_class(psk, PROLOGUE)
        except ValueError as err:  # not 32 bytes of base64
            raise DiagLinkError("The encryption key is malformed (expected 32 bytes, base64)") from err
        self._encrypt: Any = None
        self._decrypt: Any = None

    def open(self) -> None:
        """Handshake, then the confirming frame without which the device serves nothing. Uses the socket's timeout."""
        self._sock.sendall(frame(bytes([STATUS_OK]) + self._handshake.write_message()))
        while True:
            if self._buffer and self._buffer[0] != FRAME_INDICATOR:
                raise DiagLinkError("The device offers no encryption (it has no key): use --plain")
            payload = split_frame(self._buffer)
            if payload is not None:
                break
            chunk = self._sock.recv(4096)
            if not chunk:
                raise DiagLinkError("The device closed the connection during the handshake")
            self._buffer.extend(chunk)
        if not payload or payload[0] != STATUS_OK:
            raise DiagLinkError(f"The device refused the connection ({payload[1:].decode('utf-8', 'replace')})")
        try:
            self._handshake.read_message(payload[1:])
            self._encrypt, self._decrypt = self._handshake.get_ciphers()
        except Exception as err:  # InvalidTag / ValueError from the crypto stack
            raise DiagLinkError("The device's handshake answer does not match the key") from err
        self.send(b"\n")

    def read(self) -> Optional[bytes]:
        plain = self._drain()
        if plain:
            return plain
        chunk = self._sock.recv(4096)
        if not chunk:
            return None
        self._buffer.extend(chunk)
        return self._drain()

    def _drain(self) -> bytes:
        plain = bytearray()
        while (payload := split_frame(self._buffer)) is not None:
            try:
                plain.extend(self._decrypt.decrypt(payload))
            except Exception as err:  # InvalidTag: corrupted or tampered
                raise DiagLinkError("A frame from the device could not be decrypted") from err
        return bytes(plain)

    def send(self, data: bytes) -> None:
        for offset in range(0, len(data), MAX_PLAINTEXT_TO_DEVICE):
            self._sock.sendall(frame(self._encrypt.encrypt(data[offset : offset + MAX_PLAINTEXT_TO_DEVICE])))
