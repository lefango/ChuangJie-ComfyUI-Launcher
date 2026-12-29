#!/usr/bin/env python3
"""A loopback-only ComfyUI-shaped canvas fixture using Python's stdlib."""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import socket
import threading
import urllib.error
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Any
from urllib.parse import urlsplit

FIXTURE_PORT = 18188
EXTERNAL_PORT = FIXTURE_PORT + 1
WEBSOCKET_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


class FixtureState:
    def __init__(self) -> None:
        self.last_prompt: dict[str, Any] | None = None
        self.prompt_count = 0
        self.last_http_origin = ""
        self.last_http_host = ""
        self.last_websocket_origin = ""
        self.last_websocket_host = ""
        self.last_websocket_path = ""
        self.lock = threading.Lock()


def page_html(port: int, child: bool = False) -> bytes:
    title = "Fixture child page" if child else "ComfyUI Canvas Fixture"
    main = (
        '<p id="child-marker">Same-origin navigation reached /fixture-child.</p>'
        '<a href="/">Return to fixture home</a>'
        if child
        else f"""
<p>Fixture status is in-memory only. No ComfyUI installation is used.</p>
<dl><dt>location.origin</dt><dd id="origin">pending</dd><dt>location.href</dt><dd id="href">pending</dd></dl>
<section><h2>Relative HTTP APIs</h2>
<button id="stats">GET /system_stats</button> <button id="queue">GET /queue</button>
<button id="prompt">POST /prompt</button><pre id="api-result">not run</pre></section>
<section><h2>WebSocket</h2><button id="ws">Connect to /ws</button><pre id="ws-result">not connected</pre></section>
<section><h2>Navigation checks</h2>
<a id="same-origin" href="/fixture-child?check=same-origin">Open same-origin child</a>
<a id="cross-port" href="http://127.0.0.1:{EXTERNAL_PORT}/cross-port?check=external">Cross-port navigation target</a>
<a id="external-link" href="https://example.invalid/launcher-canvas?check=external" target="_blank" rel="noopener">External popup link target</a>
<button id="popup">Call window.open for external URL</button></section>
<section><h2>Permission checks</h2>
<button id="geolocation">Request geolocation (expected denied by host policy)</button>
<pre id="permission-result">not run</pre></section>
<script>
document.querySelector('#origin').textContent = location.origin;
document.querySelector('#href').textContent = location.href;
const show = (value) => document.querySelector('#api-result').textContent = JSON.stringify(value, null, 2);
document.querySelector('#stats').onclick = async () => show(await (await fetch('/system_stats')).json());
document.querySelector('#queue').onclick = async () => show(await (await fetch('/queue')).json());
document.querySelector('#prompt').onclick = async () => show(await (await fetch('/prompt', {{
  method: 'POST', headers: {{'Content-Type': 'application/json'}},
  body: JSON.stringify({{prompt: {{fixture: true}}, client_id: 'launcher-canvas-fixture'}})
}})).json());
document.querySelector('#ws').onclick = () => {{
  const scheme = location.protocol === 'https:' ? 'wss:' : 'ws:';
  const ws = new WebSocket(scheme + '//' + location.host + '/ws?clientId=launcher-canvas-fixture');
  ws.onopen = () => document.querySelector('#ws-result').textContent = 'open ' + ws.url;
  ws.onmessage = (event) => document.querySelector('#ws-result').textContent += '\\n' + event.data;
  ws.onerror = () => document.querySelector('#ws-result').textContent += '\\nerror';
}};
document.querySelector('#popup').onclick = () => window.open('https://example.invalid/launcher-canvas-popup', '_blank');
document.querySelector('#geolocation').onclick = () => navigator.geolocation.getCurrentPosition(
  () => document.querySelector('#permission-result').textContent = 'allowed',
  error => document.querySelector('#permission-result').textContent = error.code + ': ' + error.message
);
</script>
"""
    )
    body = f"""<!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>{title}</title><style>body{{font:16px system-ui;max-width:850px;margin:2rem auto;padding:0 1rem;background:#151922;color:#e8edf6}}section{{padding:1rem;margin:1rem 0;background:#202735;border-radius:8px}}button,a{{margin:.35rem;padding:.55rem;color:#b9d4ff}}pre{{white-space:pre-wrap;overflow-wrap:anywhere;background:#10151d;padding:.8rem}}dd{{overflow-wrap:anywhere}}</style></head>
<body><h1>{title}</h1>{main}</body></html>"""
    return body.encode("utf-8")


class FixtureHandler(BaseHTTPRequestHandler):
    server: "CanvasFixtureServer"

    def log_message(self, fmt: str, *args: object) -> None:
        print(f"{self.client_address[0]} {self.log_date_time_string()} {fmt % args}", flush=True)

    def send_json(self, value: Any, status: int = 200) -> None:
        data = json.dumps(value, ensure_ascii=False).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self) -> None:
        path = urlsplit(self.path).path
        if path == "/ws" and self.headers.get("Upgrade", "").lower() == "websocket":
            self.handle_websocket()
        elif path in ("/", "/index.html"):
            self.send_html(page_html(self.server.server_port))
        elif path == "/fixture-child":
            self.send_html(page_html(self.server.server_port, child=True))
        elif path == "/system_stats":
            self.send_json({
                "system": {"os": "launcher-canvas-fixture", "ram_total": 0, "ram_free": 0},
                "devices": [],
                "request_context": {"host": self.headers.get("Host", ""), "origin": self.headers.get("Origin", "")},
            })
        elif path == "/queue":
            with self.server.state.lock:
                context = {
                    "http_host": self.server.state.last_http_host,
                    "http_origin": self.server.state.last_http_origin,
                    "websocket_host": self.server.state.last_websocket_host,
                    "websocket_origin": self.server.state.last_websocket_origin,
                    "websocket_path": self.server.state.last_websocket_path,
                }
                prompt_count = self.server.state.prompt_count
            self.send_json({
                "queue_running": [],
                "queue_pending": [],
                "fixture_prompt_count": prompt_count,
                "last_request_context": context,
            })
        else:
            self.send_json({"error": "fixture route not found", "path": path}, 404)

    def do_POST(self) -> None:
        if urlsplit(self.path).path != "/prompt":
            self.send_json({"error": "fixture route not found"}, 404)
            return
        try:
            size = int(self.headers.get("Content-Length", "0"))
            if not 0 < size <= 1024 * 1024:
                raise ValueError("body length outside fixture limit")
            payload = json.loads(self.rfile.read(size))
            if not isinstance(payload, dict):
                raise ValueError("JSON body must be an object")
        except (ValueError, json.JSONDecodeError) as error:
            self.send_json({"error": str(error)}, 400)
            return
        with self.server.state.lock:
            self.server.state.prompt_count += 1
            prompt_id = f"fixture-{self.server.state.prompt_count:04d}"
            self.server.state.last_prompt = payload
            self.server.state.last_http_origin = self.headers.get("Origin", "")
            self.server.state.last_http_host = self.headers.get("Host", "")
            count = self.server.state.prompt_count
        self.send_json({"prompt_id": prompt_id, "number": count, "node_errors": {}})

    def send_html(self, data: bytes) -> None:
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        if self.server.frame_denial_headers:
            self.send_header("Content-Security-Policy", "default-src 'self'; frame-ancestors 'none'")
            self.send_header("X-Frame-Options", "DENY")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def handle_websocket(self) -> None:
        key = self.headers.get("Sec-WebSocket-Key")
        if not key or self.headers.get("Sec-WebSocket-Version") != "13":
            self.send_error(400, "invalid websocket handshake")
            return
        accept = base64.b64encode(hashlib.sha1((key + WEBSOCKET_GUID).encode("ascii")).digest()).decode("ascii")
        self.send_response(101, "Switching Protocols")
        self.send_header("Upgrade", "websocket")
        self.send_header("Connection", "Upgrade")
        self.send_header("Sec-WebSocket-Accept", accept)
        self.end_headers()
        self.wfile.flush()
        with self.server.state.lock:
            self.server.state.last_websocket_origin = self.headers.get("Origin", "")
            self.server.state.last_websocket_host = self.headers.get("Host", "")
            self.server.state.last_websocket_path = self.path
        for message in (
            {"type": "status", "data": {"status": {"exec_info": {"queue_remaining": 0}}}},
            {"type": "progress", "data": {"value": 1, "max": 1, "fixture": True}},
        ):
            payload = json.dumps(message, separators=(",", ":")).encode("utf-8")
            self.connection.sendall(bytes((0x81, len(payload))) + payload)


class CanvasFixtureServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, address: tuple[str, int]):
        super().__init__(address, FixtureHandler)
        self.state = FixtureState()
        self.frame_denial_headers = False


def read_exact(reader: Any, size: int) -> bytes:
    data = bytearray()
    while len(data) < size:
        chunk = reader.read(size - len(data))
        assert chunk, "socket closed while reading WebSocket frame"
        data.extend(chunk)
    return bytes(data)


def read_websocket_frame(reader: Any) -> str:
    first, second = read_exact(reader, 2)
    assert first == 0x81, f"expected final text frame, received 0x{first:02x}"
    length = second & 0x7F
    if length == 126:
        length = int.from_bytes(read_exact(reader, 2), "big")
    assert not second & 0x80, "server frames must not be masked"
    data = read_exact(reader, length)
    return data.decode("utf-8")


def self_test(host: str) -> None:
    server = CanvasFixtureServer((host, 0))
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = server.server_port
    base = f"http://{host}:{port}"
    expected_host = f"{host}:{port}"
    try:
        with urllib.request.urlopen(base + "/", timeout=3) as response:
            html = response.read().decode("utf-8")
            assert response.status == 200 and "location.origin" in html
            assert "textContent += '\\n' + event.data;" in html
            assert f"127.0.0.1:{EXTERNAL_PORT}" in html
            assert response.headers.get("Content-Security-Policy") is None
        server.frame_denial_headers = True
        with urllib.request.urlopen(base + "/", timeout=3) as response:
            assert response.headers.get("Content-Security-Policy") == "default-src 'self'; frame-ancestors 'none'"
            assert response.headers.get("X-Frame-Options") == "DENY"
        server.frame_denial_headers = False
        with urllib.request.urlopen(base + "/system_stats", timeout=3) as response:
            stats = json.load(response)
            assert stats["system"]["os"] == "launcher-canvas-fixture"
            assert stats["request_context"]["host"] == expected_host
        with urllib.request.urlopen(base + "/queue", timeout=3) as response:
            assert json.load(response)["queue_running"] == []
        request = urllib.request.Request(
            base + "/prompt",
            data=b'{"prompt":{"fixture":true}}',
            headers={"Content-Type": "application/json", "Origin": base},
        )
        with urllib.request.urlopen(request, timeout=3) as response:
            assert json.load(response)["prompt_id"] == "fixture-0001"
        invalid_request = urllib.request.Request(
            base + "/prompt",
            data=b"[]",
            headers={"Content-Type": "application/json", "Origin": base},
        )
        try:
            urllib.request.urlopen(invalid_request, timeout=3)
        except urllib.error.HTTPError as error:
            assert error.code == 400
            error.close()
        else:
            raise AssertionError("fixture must reject a non-object prompt body")
        with urllib.request.urlopen(base + "/fixture-child", timeout=3) as response:
            assert "child-marker" in response.read().decode("utf-8")
        connection = socket.create_connection((host, port), timeout=3)
        key = base64.b64encode(b"fixture-key-1234").decode("ascii")
        connection.sendall((
            f"GET /ws?clientId=self-test HTTP/1.1\r\nHost: {expected_host}\r\n"
            "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
            f"Sec-WebSocket-Key: {key}\r\nOrigin: {base}\r\n\r\n"
        ).encode("ascii"))
        with connection.makefile("rwb", buffering=0) as stream:
            status = stream.readline()
            headers = bytearray(status)
            while True:
                line = stream.readline()
                headers.extend(line)
                if line == b"\r\n":
                    break
            assert b"101 Switching Protocols" in headers
            accept = base64.b64encode(hashlib.sha1((key + WEBSOCKET_GUID).encode("ascii")).digest())
            assert b"Sec-WebSocket-Accept: " + accept in headers
            messages = [json.loads(read_websocket_frame(stream)) for _ in range(2)]
        connection.close()
        assert [message["type"] for message in messages] == ["status", "progress"]
        assert server.state.last_http_origin == base
        assert server.state.last_http_host == expected_host
        assert server.state.last_websocket_origin == base
        assert server.state.last_websocket_host == expected_host
        assert server.state.last_websocket_path == "/ws?clientId=self-test"
        print("PASS: homepage, same-origin child, GET APIs, in-memory POST /prompt, WebSocket handshake and two messages")
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1", choices=("127.0.0.1", "localhost"), help="loopback bind address")
    parser.add_argument("--port", type=int, default=FIXTURE_PORT, help="fixture HTTP and WebSocket port")
    parser.add_argument("--self-test", action="store_true", help="run local HTTP and WebSocket checks and exit")
    parser.add_argument("--frame-deny", action="store_true", help="add CSP frame-ancestors 'none' and X-Frame-Options: DENY to HTML")
    args = parser.parse_args()
    if args.self_test:
        self_test(args.host)
        return
    server = CanvasFixtureServer((args.host, args.port))
    server.frame_denial_headers = args.frame_deny
    print(f"Fixture ready at http://{args.host}:{server.server_port}/ (HTTP and WebSocket)", flush=True)
    if args.frame_deny:
        print("HTML includes CSP frame-ancestors 'none' and X-Frame-Options: DENY.", flush=True)
    print("Press Ctrl+C to stop this fixture process.", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
