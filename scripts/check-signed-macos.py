#!/usr/bin/env python3
"""Exercise a signed Moonwake build with MOONWAKE_SIGNED_CHECKS enabled."""
import argparse
import http.server
from pathlib import Path
import subprocess
import tempfile
import threading
import uuid
import wave


class TestLibrary(http.server.BaseHTTPRequestHandler):
    def do_PROPFIND(self):
        if self.path != "/":
            return self.send_error(404)
        body = b"""<D:multistatus xmlns:D="DAV:">
        <D:response><D:href>/</D:href><D:propstat>
        <D:prop><D:resourcetype><D:collection/></D:resourcetype></D:prop>
        <D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>
        <D:response><D:href>/probe.wav</D:href><D:propstat>
        <D:prop><D:resourcetype/><D:getcontentlength>128</D:getcontentlength></D:prop>
        <D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response></D:multistatus>"""
        self.send_response(207)
        self.send_header("Content-Type", "application/xml")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def check(build, mode):
    app = build / "Moonwake_artefacts/Release/Moonwake.app"
    cache = (build / "CMakeCache.txt").read_text().splitlines()
    if "MOONWAKE_SIGNED_CHECKS:BOOL=ON" not in cache or b"--moonwake-check" not in (app / "Contents/MacOS/Moonwake").read_bytes():
        raise SystemExit("Rebuild Moonwake with -DMOONWAKE_SIGNED_CHECKS=ON.")
    if mode in ("sandbox", "library") and "MOONWAKE_DISTRIBUTION_CHANNEL:STRING=APPSTORE" not in cache:
        raise SystemExit("Select an APPSTORE build for this check.")
    if mode == "session" and "MOONWAKE_DISTRIBUTION_CHANNEL:STRING=OPENSOURCE" not in cache:
        raise SystemExit("Select a direct build to check the system media service.")
    subprocess.run(["codesign", "--verify", "--strict", "--deep", "--test-requirement",
                    '=identifier "com.samkuler.moonwake" and anchor apple generic', app], check=True)

    with tempfile.TemporaryDirectory(prefix="signed-", dir=build) as work:
        token = uuid.uuid4().hex

        def launch(operation, *params):
            log = Path(work) / (operation + ".txt")
            background = [] if operation == "select" else ["-g"]
            subprocess.run(["open", "-n", "-W", *background, "--stdout", log, "--stderr", "/dev/null",
                            app, "--args", "--moonwake-check", operation, *map(str, params)], check=True)
            result = log.read_text()
            print(result, end="", flush=True)
            if "checkResult=0" not in result.splitlines():
                raise SystemExit(f"{operation} did not complete successfully")

        if mode == "sandbox":
            launch("write", token)
            with http.server.HTTPServer(("127.0.0.1", 0), TestLibrary) as server:
                worker = threading.Thread(target=server.serve_forever, daemon=True)
                worker.start()
                try:
                    launch("restore", token, server.server_port)
                finally:
                    server.shutdown()
                    worker.join()
        elif mode == "library":
            folder = Path(work) / "Moonwake Test Library"
            folder.mkdir()
            with wave.open(str(folder / "Moonwake.wav"), "wb") as audio:
                audio.setparams((2, 2, 48000, 0, "NONE", "NONE"))
                audio.writeframes(b"\x00\x01\x00\xff" * 48000)
            info = folder.stat()
            print("Choose this folder in Moonwake:", folder, flush=True)
            for operation in ("select", "reopen"):
                launch(operation, token, folder, info.st_dev, info.st_ino)
        else:
            launch(mode)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("mode", choices=["sandbox", "library", "music", "music-authorise", "session"],
                        help="library opens a folder picker, music-authorise may prompt for Automation access")
    options = parser.parse_args()
    check(options.build.resolve(), options.mode)
