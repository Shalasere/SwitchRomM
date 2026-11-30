#!/usr/bin/env python3
"""Save sync against a fake RomM: local files and synthetic bytes only."""
import email.parser
import email.policy
import hashlib
import http.server
import json
import pathlib
import subprocess
import sys
import tempfile
import threading
import urllib.parse

saves = {}          # id -> {"file_name", "bytes", "updated_at"}
uploads = []        # query strings of uploads
refuse = [False]    # answer 403 to everything
rom_name = ["Game"] # ROM 13's name on the server


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def reply(self, code, body=b"", ctype="application/json"):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def checked(self):
        if refuse[0]:
            self.reply(403, b'{"detail":"Forbidden"}')
            return False
        if self.headers.get("Authorization") != "Bearer fixture-token":
            self.reply(401)
            return False
        return True

    def do_GET(self):
        if not self.checked():
            return
        url = urllib.parse.urlparse(self.path)
        if url.path == "/api/saves":
            assert urllib.parse.parse_qs(url.query)["rom_id"] == ["13"]
            items = [{"id": sid, "rom_id": 13, "emulator": s.get("emulator", "retroarch"), "file_name": s["file_name"], "file_size_bytes": len(s["bytes"]),
                      "content_hash": hashlib.md5(s["bytes"]).hexdigest(), "updated_at": s["updated_at"]}
                     for sid, s in saves.items()]
            self.reply(200, json.dumps(items).encode())
        elif url.path == "/api/roms/13":
            self.reply(200, json.dumps({"id": 13, "name": rom_name[0]}).encode())
        elif url.path.startswith("/api/saves/") and url.path.endswith("/content"):
            sid = int(url.path.split("/")[3])
            self.reply(200, saves[sid]["bytes"], "application/octet-stream")
        else:
            self.reply(404)

    def do_POST(self):
        if not self.checked():
            return
        url = urllib.parse.urlparse(self.path)
        body = self.rfile.read(int(self.headers["Content-Length"]))
        message = email.parser.BytesParser(policy=email.policy.HTTP).parsebytes(
            b"Content-Type: " + self.headers["Content-Type"].encode() + b"\r\n\r\n" + body)
        part = next(p for p in message.iter_parts() if p.get_param("name", header="content-disposition") == "saveFile")
        uploads.append(urllib.parse.parse_qs(url.query))
        sid = max(saves, default=0) + 1
        saves[sid] = {"file_name": part.get_filename(), "bytes": part.get_payload(decode=True),
                      "updated_at": f"2026-12-0{sid}T10:00:00+00:00"}
        s = saves[sid]
        self.reply(201, json.dumps({"id": sid, "file_name": s["file_name"], "updated_at": s["updated_at"],
                                    "content_hash": hashlib.md5(s["bytes"]).hexdigest(),
                                    "file_size_bytes": len(s["bytes"])}).encode())


def main(binary):
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{server.server_address[1]}"
    with tempfile.TemporaryDirectory() as tmp:
        work = pathlib.Path(tmp)
        (work / "roms/gba/Game_13").mkdir(parents=True)
        (work / "roms/gba/Game_13/Game.gba").write_bytes(b"rom" * 100)
        save = work / "saves/mGBA/Game.srm"
        save.parent.mkdir(parents=True)

        def sync(*extra):
            out = subprocess.run([binary, base, str(work), *extra], capture_output=True, text=True, timeout=30)
            return out.stdout.strip()

        def check(name, got, want):
            ok = got.startswith(want)
            print(("PASS " if ok else "FAIL ") + name + ("" if ok else f": got {got!r}, want {want!r}"))
            return ok

        results = []
        results.append(check("no saves anywhere", sync(), "NoSave 13"))

        save.write_bytes(b"first save")
        results.append(check("console save uploads", sync(), "Uploaded 13"))
        q = uploads[-1]
        results.append(check("upload uses the autosave slot and retroarch",
                             f"{q.get('slot')} {q.get('emulator')} {saves[1]['file_name']}",
                             "['autosave'] ['retroarch'] Game.srm"))
        results.append(check("same bytes are in sync", sync(), "InSync 13"))

        saves[2] = {"file_name": "Game [2026-12-02].srm", "bytes": b"newer from another device",
                    "updated_at": "2026-12-02T10:00:00+00:00"}
        results.append(check("newer RomM save downloads", sync(), "Downloaded 13"))
        results.append(check("console save replaced", save.read_bytes().decode(), "newer from another device"))
        backups = list((work / "backups/13").iterdir())
        results.append(check("old save backed up", backups[0].read_bytes().decode() if backups else "", "first save"))

        save.write_bytes(b"played on the switch")
        saves[3] = {"file_name": "Game [2026-12-03].srm", "bytes": b"played elsewhere",
                    "updated_at": "2026-12-03T10:00:00+00:00"}
        results.append(check("both changed is a conflict", sync(), "Conflict 13"))
        results.append(check("conflict leaves the console save", save.read_bytes().decode(), "played on the switch"))
        results.append(check("a choice made on other saves asks again",
                             sync("upload", "stale-id", hashlib.md5(b"played on the switch").hexdigest()), "Conflict 13"))
        results.append(check("keeping the console's save uploads it",
                             sync("upload", "3", hashlib.md5(b"played on the switch").hexdigest()), "Uploaded 13"))
        results.append(check("and overwrites RomM's newer save", str(uploads[-1].get("overwrite")), "['true']"))
        results.append(check("then in sync", sync(), "InSync 13"))

        saves[5] = {"file_name": "Game.sav", "bytes": b"from another emulator", "emulator": "mgba",
                    "updated_at": "2026-12-05T10:00:00+00:00"}
        results.append(check("other emulators' saves are ignored", sync(), "InSync 13"))
        del saves[5]

        aside = save.with_name("Game.srm.romm-old")
        save.rename(aside)
        results.append(check("an interrupted replacement is restored", sync(), "InSync 13"))
        results.append(check("restored save in place", save.read_bytes().decode(), "played on the switch"))
        aside.write_bytes(b"left over")
        results.append(check("a leftover beside a save is left to the user", sync(), "Skipped 13"))
        aside.unlink()

        rom_name[0] = "Another Game"
        results.append(check("a folder that is not this server's ROM is skipped", sync(), "Skipped 13"))
        rom_name[0] = "Game"

        (work / "roms/snes/Game_14").mkdir(parents=True)
        (work / "roms/snes/Game_14/Game.sfc").write_bytes(b"rom" * 100)
        results.append(check("two games with one save name are skipped", " | ".join(sorted(l[:10] for l in sync().splitlines())), "Skipped 13 | Skipped 14"))
        import shutil
        shutil.rmtree(work / "roms/snes")

        refuse[0] = True
        results.append(check("missing permission is reported", sync().replace("\n", " "), "Failed 13"))
        results.append(check("and flagged for re-pairing", sync().splitlines()[-1], "notPermitted"))
    server.shutdown()
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
