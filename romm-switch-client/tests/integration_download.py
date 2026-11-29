#!/usr/bin/env python3
"""Local-only integration checks using synthetic bytes, never real ROMs/accounts."""
import http.server
import json
import pathlib
import socket
import subprocess
import sys
import tempfile
import threading

SMALL = b"small fixture\x00" * 64
LARGE = bytes(range(256)) * 8192


def run_case(binary, mode):
    requests = []
    interrupted = False
    refreshed = False
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_HEAD(self):
            self.respond(head=True)

        def do_GET(self):
            self.respond(head=False)

        def respond(self, head):
            nonlocal interrupted, refreshed
            requests.append((self.command, self.path, self.headers.get("Range")))
            expected_auth = "Basic dXNlcjpwYXNz" if mode == "basic" else "Bearer fixture-token"
            if mode == "external" and self.path != "/api/roms/13":
                expected_auth = None
            if self.headers.get("Authorization") != expected_auth:
                self.send_error(401)
                return
            if self.path == "/api/roms/13":
                # RomM 5.4 shape: no "path"; the ROM folder's full_path plus each file's
                # file_path (its folder) and full_path. large.bin sits in a subfolder.
                rom_dir = "roms/test/Fixture"
                files = [
                    {"id": 9, "file_name": "small file.bin", "file_size_bytes": len(SMALL)},
                    {"id": 10, "file_name": "large.bin", "file_size_bytes": len(LARGE)},
                ]
                for f, folder in zip(files, (rom_dir, rom_dir + "/data")):
                    full_path = f"{folder}/{f['file_name']}"
                    if mode == "legacy":
                        # Older RomM releases sent the path inside the ROM folder as "path".
                        f["path"] = full_path[len(rom_dir) + 1:]
                        continue
                    f.update({"file_path": folder, "full_path": full_path, "is_top_level": folder == rom_dir,
                              "category": "game", "missing_from_fs": False})
                if mode == "clash":
                    # Two files whose names differ only in case land on one FAT32/exFAT file.
                    files[0]["path"], files[1]["path"] = "Disc.bin", "disc.bin"
                if mode == "missing":
                    files.append({"id": 11, "file_name": "gone.bin", "file_size_bytes": 10, "file_path": rom_dir,
                                  "full_path": f"{rom_dir}/gone.bin", "is_top_level": True, "category": "game",
                                  "missing_from_fs": True})
                if mode == "external":
                    for f in files:
                        from urllib.parse import quote
                        f["download_url"] = f"http://localhost:{server.server_port}/api/roms/{f['id']}/files/content/{quote(f['file_name'])}"
                rom = {"id": 13, "fs_path": "roms/test", "fs_name": "Fixture", "has_multiple_files": True,
                       "has_simple_single_file": False, "has_nested_single_file": False, "files": files}
                if mode != "legacy":
                    rom["full_path"] = rom_dir
                body = json.dumps(rom).encode()
                self.send_response(200)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                if not head:
                    self.wfile.write(body)
                return
            if mode.isdigit():
                self.send_error(int(mode))
                return
            if head and mode == "head405":
                self.send_error(405)
                return
            if self.path == "/api/roms/9/files/content/small%20file.bin":
                body = SMALL
            elif self.path == "/api/roms/10/files/content/large.bin":
                body = LARGE
            else:
                self.send_error(404)
                return
            if mode == "refresh" and head and body == SMALL and not refreshed:
                refreshed = True
                self.send_response(200)
                self.send_header("Content-Length", "1")
                self.end_headers()
                return
            start, end = 0, len(body) - 1
            range_header = self.headers.get("Range")
            if range_header:
                start_s, end_s = range_header.removeprefix("bytes=").split("-", 1)
                start = int(start_s)
                if end_s:
                    end = int(end_s)
                if mode == "shortrange" and body == LARGE and range_header != "bytes=0-0":
                    end = start + 9  # a 206 that stops before the end of the file
            if mode == "short" and body == LARGE and not head and not range_header:
                # A 200 whose Content-Length (and body) is shorter than the file.
                self.send_response(200)
                self.send_header("Content-Length", "1000")
                self.end_headers()
                self.wfile.write(body[:1000])
                return
            self.send_response(206 if range_header else 200)
            self.send_header("Content-Length", str(end - start + 1))
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("ETag", '"v2"')
            if range_header:
                self.send_header("Content-Range", f"bytes {start}-{end}/{len(body)}")
            self.end_headers()
            if head:
                return
            if mode in ("disconnect", "shortrange") and body == LARGE and not interrupted and not range_header:
                interrupted = True
                self.wfile.write(body[:len(body)//2])
                self.wfile.flush()
                self.connection.shutdown(socket.SHUT_WR)
                return
            self.wfile.write(body[start:end+1])

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        with tempfile.TemporaryDirectory(prefix="switchromm-integration-") as tmp:
            expected = {"401": "authentication failed", "403": "access denied", "404": "file not found on the server",
                        "short": "to complete the file", "shortrange": "to complete the file",
                        "clash": "would both be saved as"}
            if mode == "existing":
                folder = pathlib.Path(tmp) / "test" / "Fixture_13"
                folder.mkdir(parents=True)
                (folder / "small file.bin").write_bytes(SMALL)
                (folder / "data").mkdir()
                (folder / "data" / "large.bin").write_bytes(LARGE)
            if mode in ("tempcomplete", "stalemanifest", "replaced"):
                # Temp layout written by the downloader: temp/<platform>/<romId>/<fileId>/<title>_<romId>.tmp
                part_dir = pathlib.Path(tmp) / "temp" / "test" / "13" / "10" / "Fixture_13.tmp"
                part_dir.mkdir(parents=True)
                validator = None
                if mode == "tempcomplete":
                    # Every byte already downloaded; only finalize was interrupted.
                    total, data = len(LARGE), LARGE
                elif mode == "replaced":
                    # Half of an older file of the same size, recorded under the old ETag. The
                    # server now serves a different version, so these bytes must be discarded.
                    total, data, validator = len(LARGE), b"\xbb" * (len(LARGE) // 2), 'etag:"v1"'
                else:
                    # Parts from an older, different server file must never be reused.
                    total, data = len(LARGE) + 1000, b"\xaa" * len(LARGE)
                (part_dir / "00.part").write_bytes(data)
                url = f"http://127.0.0.1:{server.server_port}/api/roms/10/files/content/large.bin"
                manifest = {
                    "romm_id": "13", "file_id": "10", "fs_name": "large.bin", "url": url,
                    "total_size": total, "part_size": total,
                    "parts": [{"index": 0, "size": total, "sha256": ""}],
                }
                if validator:
                    manifest["validator"] = validator
                (part_dir / "manifest.json").write_text(json.dumps(manifest))
            result = subprocess.run([
                str(binary), f"http://127.0.0.1:{server.server_port}", tmp,
                "failure" if mode in expected else ("basic" if mode == "basic" else "success"), expected.get(mode, ""),
            ], capture_output=True, text=True, timeout=30, cwd=tmp)
            if mode == "missing":
                # A file RomM flags missing_from_fs is never requested; the ROM is refused up front.
                assert result.returncode == 3, (mode, result.returncode, result.stdout, result.stderr)
                assert "missing on the server; rescan the library in RomM" in result.stderr, result.stderr
                assert all(path == "/api/roms/13" for _, path, _ in requests), requests
                print(f"PASS {mode}")
                return
            assert result.returncode == 0, (mode, result.returncode, result.stdout, result.stderr)
            if mode not in expected:
                outputs = [p for p in pathlib.Path(tmp).rglob("*") if p.is_file() and p.suffix == ".bin"]
                assert len(outputs) == 2, (mode, outputs)
                assert sorted(p.relative_to(tmp).as_posix() for p in outputs) == [
                    "test/Fixture_13/data/large.bin", "test/Fixture_13/small file.bin"], (mode, outputs)
                assert sorted(p.read_bytes() for p in outputs) == sorted([SMALL, LARGE]), mode
                # Correct metadata for a tiny file must not cause redundant refresh.
                assert sum(path == "/api/roms/13" for _, path, _ in requests) == (2 if mode == "refresh" else 1), requests
                if mode == "existing":
                    assert all(path == "/api/roms/13" for _, path, _ in requests), requests
                if mode == "head405":
                    assert any(method == "GET" and r == "bytes=0-0" for method, _, r in requests)
                large_body_gets = [r for m, path, r in requests
                                   if m == "GET" and path.endswith("/large.bin") and r != "bytes=0-0"]
                if mode == "tempcomplete":
                    assert not large_body_gets, requests
                if mode in ("stalemanifest", "replaced"):
                    assert large_body_gets, requests
                if mode == "replaced":
                    assert all(r is None for r in large_body_gets), requests  # restarted, not resumed
                if mode == "disconnect":
                    assert interrupted
                    assert any(r and r != "bytes=0-0" for _, _, r in requests), requests
            print(f"PASS {mode}")
    finally:
        server.shutdown()
        server.server_close()
        thread.join()


if __name__ == "__main__":
    binary = pathlib.Path(sys.argv[1]).resolve()
    for mode in ("bundle", "legacy", "basic", "external", "existing", "head405", "disconnect", "refresh",
                 "tempcomplete", "stalemanifest", "replaced", "missing", "short", "shortrange", "clash", "401", "403", "404"):
        run_case(binary, mode)
