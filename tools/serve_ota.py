"""
Serve firmware.bin over HTTPS for OTA.

Reuses the broker's certificate: same host, same address, and its SAN already
carries the IP the device dials, so no extra certificate is needed.

Paths are derived from this file's location, so run it from anywhere:
    python tools/serve_ota.py
    
"""

import functools
import http.server
import ssl
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / ".pio" / "build" / "esp32-s3-devkitc-1"
CERTS = ROOT / "certs"
PORT = 8000

ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ctx.load_cert_chain(CERTS / "server.crt", CERTS / "server.key")

handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(BUILD))
httpd = http.server.HTTPServer(("0.0.0.0", PORT), handler)
httpd.socket = ctx.wrap_socket(httpd.socket, server_side=True)

print(f"Serving {BUILD} over HTTPS on port {PORT}")
httpd.serve_forever()
