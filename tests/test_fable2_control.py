#!/usr/bin/env python3
"""Unit tests for tools/fable2_control.py token resolution and auth handshake."""

from __future__ import annotations

import importlib.util
import io
import json
import os
from pathlib import Path
import socket
import tempfile
import threading
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
TOOL_PATH = ROOT / "tools" / "fable2_control.py"


def load_control_module():
    spec = importlib.util.spec_from_file_location("fable2_control", TOOL_PATH)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


class Fable2ControlTokenTests(unittest.TestCase):
    def setUp(self):
        self.mod = load_control_module()

    def test_resolve_token_precedence(self):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            explicit_file = tmp_path / "explicit.token"
            explicit_file.write_text("file-token-123\n", encoding="utf-8")
            cwd_file = tmp_path / "remote_control.token"
            cwd_file.write_text("cwd-token-789\n", encoding="utf-8")

            with mock.patch.dict(os.environ, {"FABLE2_REMOTE_TOKEN": "env-token-456"}):
                # 1. Explicit --token wins over everything.
                self.assertEqual(
                    self.mod.resolve_token("cli-token", str(explicit_file)),
                    "cli-token",
                )
                # 2. --token-file wins over env var and CWD file.
                self.assertEqual(
                    self.mod.resolve_token("", str(explicit_file)),
                    "file-token-123",
                )
                # 3. Env var wins over CWD file.
                orig_cwd = os.getcwd()
                try:
                    os.chdir(tmp_path)
                    self.assertEqual(self.mod.resolve_token("", ""), "env-token-456")
                finally:
                    os.chdir(orig_cwd)

            # 4. Auto-discovered CWD remote_control.token used when env var is absent.
            with mock.patch.dict(os.environ, {}, clear=False):
                os.environ.pop("FABLE2_REMOTE_TOKEN", None)
                orig_cwd = os.getcwd()
                try:
                    os.chdir(tmp_path)
                    self.assertEqual(self.mod.resolve_token("", ""), "cwd-token-789")
                finally:
                    os.chdir(orig_cwd)

    def test_run_sends_auth_before_command(self):
        received: list[dict] = []
        srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        srv.bind(("127.0.0.1", 0))
        port = srv.getsockname()[1]
        srv.listen(1)

        def handle():
            conn, _ = srv.accept()
            with conn:
                buf = b""
                authed = False
                while True:
                    chunk = conn.recv(4096)
                    if not chunk:
                        break
                    buf += chunk
                    while b"\n" in buf:
                        line, buf = buf.split(b"\n", 1)
                        req = json.loads(line.decode("utf-8"))
                        received.append(req)
                        if req.get("cmd") == "auth":
                            if req.get("token") == "expected-secret":
                                authed = True
                                conn.sendall(b'{"ok":true}\n')
                            else:
                                conn.sendall(b'{"ok":false,"error":"bad token"}\n')
                        elif not authed:
                            conn.sendall(b'{"ok":false,"error":"auth required"}\n')
                        else:
                            conn.sendall(b'{"ok":true,"pong":true}\n')

        t = threading.Thread(target=handle, daemon=True)
        t.start()
        try:
            with mock.patch("sys.stdout", new_callable=io.StringIO) as out:
                rc = self.mod.run("127.0.0.1", port, "expected-secret", {"cmd": "ping"})
            self.assertEqual(rc, 0)
            self.assertEqual(json.loads(out.getvalue()), {"ok": True, "pong": True})
            self.assertEqual(
                received,
                [
                    {"cmd": "auth", "token": "expected-secret"},
                    {"cmd": "ping"},
                ],
            )
        finally:
            t.join(timeout=5)
            srv.close()


if __name__ == "__main__":
    unittest.main()
