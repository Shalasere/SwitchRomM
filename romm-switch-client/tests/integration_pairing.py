#!/usr/bin/env python3
"""Production POST transport + pairing controller + persistence over localhost."""
import http.server
import json
import pathlib
import subprocess
import sys
import tempfile
import threading


def run(binary):
    requests = []
    polls = 0
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *_): pass
        def reply(self, status, data):
            body = json.dumps(data).encode()
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        def do_POST(self):
            nonlocal polls
            assert self.headers.get("Authorization") is None
            assert self.headers.get("Content-Type") == "application/json"
            data = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            requests.append((self.path, data))
            if self.path == "/api/auth/device/init":
                assert data["requested_scopes"] == ["platforms.read", "roms.read"]
                assert data["client_device_identifier"].startswith("switchromm-")
                self.reply(201, dict(device_code="secret", user_code="ABCD-EFGH",
                    verification_path="/pair/device", verification_path_complete="/pair/device?user_code=ABCD-EFGH",
                    expires_in=60, interval=1))
            elif self.path == "/api/auth/device/token":
                assert data == {"device_code": "secret"}
                polls += 1
                if polls == 1:
                    self.reply(400, {"detail": "authorization_pending"})
                else:
                    self.reply(200, dict(access_token="rmm_fixture", device_id="fixture-device",
                        scopes=["platforms.read", "roms.read"], expires_at=None))
            else:
                self.reply(404, {})
        def do_GET(self):
            assert self.path == "/api/platforms"
            assert self.headers.get("Authorization") == "Bearer rmm_fixture"
            self.reply(200, [{"id": 3, "slug": "gb", "display_name": "Game Boy", "rom_count": 1}])
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        with tempfile.TemporaryDirectory(prefix="switchromm-pairing-") as directory:
            record = pathlib.Path(directory) / "auth.json"
            result = subprocess.run([str(binary), f"http://127.0.0.1:{server.server_port}", str(record)],
                capture_output=True, text=True, timeout=25)
            assert result.returncode == 0, (result.returncode, result.stdout, result.stderr)
            assert "rmm_fixture" not in result.stdout + result.stderr
            data = json.loads(record.read_text())
            assert data["access_token"] == "rmm_fixture"
            assert data["device_id"] == "fixture-device"
            assert polls == 2
            assert len(requests) == 3
            print("PASS pairing POST bodies, pending polling, token use, recoverable persistence and restore")
    finally:
        server.shutdown()
        server.server_close()
        thread.join()

if __name__ == "__main__":
    run(pathlib.Path(sys.argv[1]).resolve())
