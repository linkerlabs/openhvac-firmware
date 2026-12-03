"""The sniffer's side of the diagnostic port, against a scripted socket and a fake handshake (no aioesphomeapi)."""

import socket
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from toolchain import diag_link  # noqa: E402
from toolchain.sniffer import colorize_frame_line  # noqa: E402


class FakeSocket:
    def __init__(self, *chunks):
        self.chunks = list(chunks)
        self.sent = b""

    def recv(self, size):
        if not self.chunks:
            raise socket.timeout()
        return self.chunks.pop(0)

    def sendall(self, data):
        self.sent += data


class FakeCipher:
    def encrypt(self, data):
        return b"E" + data

    def decrypt(self, data):
        if not data.startswith(b"E"):
            raise ValueError("bad tag")
        return data[1:]


class FakeHandshake:
    def __init__(self, psk, prologue):
        if psk != "key":
            raise ValueError("bad key")
        self.prologue = prologue

    def write_message(self):
        return b"hello"

    def read_message(self, data):
        if data != b"reply":
            raise ValueError("bad reply")

    def get_ciphers(self):
        return FakeCipher(), FakeCipher()


REPLY = diag_link.frame(b"\x00reply")


class NoiseLinkTests(unittest.TestCase):
    def open_link(self, *chunks):
        sock = FakeSocket(*chunks)
        link = diag_link.NoiseLink(sock, "key", FakeHandshake)
        link.open()
        return sock, link

    def test_speaks_first_and_confirms_with_an_encrypted_frame(self):
        sock, _ = self.open_link(REPLY[:2], REPLY[2:])
        self.assertEqual(sock.sent, diag_link.frame(b"\x00hello") + diag_link.frame(b"E\n"))

    def test_joins_frames_split_over_reads_and_frames_sent_with_the_reply(self):
        banner = diag_link.frame(b"Ebann") + diag_link.frame(b"Eer")
        sock, link = self.open_link(REPLY + banner[:4], banner[4:])
        text = b""
        while len(text) < 6:
            text += link.read()
        self.assertEqual(text, b"banner")

    def test_unkeyed_unit_is_not_accepted(self):
        with self.assertRaisesRegex(diag_link.DiagLinkError, "no encryption"):
            self.open_link(b"\n=====")

    def test_reject_reason_is_reported(self):
        with self.assertRaisesRegex(diag_link.DiagLinkError, "Handshake MAC failure"):
            self.open_link(diag_link.frame(b"\x01Handshake MAC failure"))

    def test_undecryptable_frame_ends_the_session(self):
        _, link = self.open_link(REPLY, diag_link.frame(b"plain"))
        with self.assertRaises(diag_link.DiagLinkError):
            link.read()

    def test_malformed_key_is_reported_without_the_key(self):
        with self.assertRaises(diag_link.DiagLinkError) as caught:
            diag_link.NoiseLink(FakeSocket(), "not-it-secret", FakeHandshake)
        self.assertNotIn("not-it-secret", str(caught.exception))

    def test_client_input_is_split_to_the_device_limit(self):
        sock, link = self.open_link(REPLY)
        sock.sent = b""
        link.send(b"x" * 40)
        self.assertEqual(sock.sent, diag_link.frame(b"E" + b"x" * 32) + diag_link.frame(b"E" + b"x" * 8))


class PlainLinkTests(unittest.TestCase):
    def test_passes_the_stream_through(self):
        link = diag_link.PlainLink(FakeSocket(b"banner", b""))
        self.assertEqual(link.read(), b"banner")
        self.assertIsNone(link.read())

    def test_a_keyed_unit_names_the_variable_to_set(self):
        link = diag_link.PlainLink(FakeSocket(diag_link.frame(b"\x01Encryption required")), "MY_KEY")
        with self.assertRaisesRegex(diag_link.DiagLinkError, "MY_KEY"):
            link.read()


class SnifferColourTests(unittest.TestCase):
    def test_every_highlighted_line_kind_can_be_coloured(self):
        for tag in ("TX ->", "[HVAC-STATE]", "[HVAC-LIB]", "[OPENHVAC:DEBUG]", "[SYS-HEALTH]", "[OPENHVAC:ROLLBACK]"):
            self.assertIn(tag.split()[0], colorize_frame_line(f"x {tag} y"))


if __name__ == "__main__":
    unittest.main()
