import json
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


def argument(name, fallback):
    try:
        return sys.argv[sys.argv.index(name) + 1]
    except (ValueError, IndexError):
        return fallback


class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path == "/system_stats":
            body = json.dumps({"system": {"comfyui_version": "fixture"}}).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        self.send_response(404)
        self.end_headers()

    def log_message(self, format, *args):
        return


def main():
    host = argument("--listen", "127.0.0.1")
    port = int(argument("--port", "8188"))
    print("fixture server starting", flush=True)
    for index in range(260):
        print(f"fixture-line-{index:03d}", flush=True)
    print("fixture server ready", flush=True)
    ThreadingHTTPServer((host, port), Handler).serve_forever()


if __name__ == "__main__":
    main()
