import importlib.util
from pathlib import Path
import tempfile
import unittest


def _load_module():
    path = Path(__file__).resolve().parent.parent / "scripts" / "runtime" / "finish-exited-client.py"
    spec = importlib.util.spec_from_file_location("finish_exited_client", path)
    mod = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(mod)
    return mod


def _tp_encode(data: bytes) -> bytes:
    enc = bytes(i ^ (0xEF if i & 1 else 0xA5) for i in range(256))
    return data.translate(enc)


class TestFinishExitedClient(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.mod = _load_module()

    def _check_log(self, content: bytes) -> bool:
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "Client.log"
            p.write_bytes(content)
            return self.mod.final_close(p, self.mod.ident(p.stat()))

    def test_plain_and_bom_plain_terminal_logs(self):
        body = (
            b"[2026.12.01-19.32.03:729][670][GameThread]LogExit: Exiting.\r\n"
            b"[2026.12.01-19.32.03:729][670]Log file closed, 2026.12.01-19.32.03\r\n"
        )
        self.assertTrue(self._check_log(body))
        self.assertTrue(self._check_log(b"\xef\xbb\xbf" + body))

    def test_tp_encoded_initial_and_rotated_headers(self):
        body = (
            b"[2026.12.01-19.32.03:729][670][GameThread]LogExit: Exiting.\r\n"
            b"[2026.12.01-19.32.03:729][670]Log file closed, 2026.12.01-19.32.03\r\n"
        )
        encoded_body = _tp_encode(body)
        # Initial \x00TP header, plain UTF-8 BOM + TP body, and UE4 20 MiB
        # rotated headers (re-XORed magic: a5 f1 f5 and 4a 1e 1a).
        for header in (b"\x00TP", b"\xef\xbb\xbf", b"\xa5\xf1\xf5", b"\x4a\x1e\x1a"):
            with self.subTest(header=header.hex()):
                self.assertTrue(self._check_log(header + encoded_body))

    def test_rotation_close_without_logexit_is_not_terminal(self):
        rotation_tail = (
            b"[2026.12.01-19.03.39:616][647][GameThread]FileSize 20971711 Is Larger Than Size In Setting, Create New OutputDeviceFile~\r\n"
            b"[2026.12.01-19.03.39:616][647][GameThread]Log file closed, 2026.12.01-19.03.39\r\n"
        )
        for header in (b"\x00TP", b"\xa5\xf1\xf5", b"\x4a\x1e\x1a"):
            with self.subTest(header=header.hex()):
                self.assertFalse(self._check_log(header + _tp_encode(rotation_tail)))

    def test_trailing_lines_after_close_rejected(self):
        body = (
            b"[2026.12.01-19.32.03:729][670][GameThread]LogExit: Exiting.\r\n"
            b"[2026.12.01-19.32.03:729][670]Log file closed, 2026.12.01-19.32.03\r\n"
            b"extra\r\n"
        )
        self.assertFalse(self._check_log(b"\x4a\x1e\x1a" + _tp_encode(body)))


if __name__ == "__main__":
    unittest.main()
