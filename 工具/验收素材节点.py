"""Run a real, isolated ComfyUI material-node acceptance.

The script owns every mutable path under ``--root``. It loads the launcher
bundle through an extra model paths file, creates a fixture image library,
executes the bundled material node into SaveImage, and compares it with the
native LoadImage path. It never copies the material source into ComfyUI/input.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time
import urllib.error
import urllib.request

from PIL import Image


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def request_json(url: str, *, method: str = "GET", body: dict | None = None) -> dict:
    data = None if body is None else json.dumps(body, ensure_ascii=False).encode("utf-8")
    request = urllib.request.Request(url, data=data, method=method, headers={"Content-Type": "application/json"})
    with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request, timeout=10) as response:
        return json.loads(response.read().decode("utf-8"))


def wait_for_server(base_url: str, process: subprocess.Popen[str]) -> None:
    deadline = time.monotonic() + 180
    last_error = ""
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f"ComfyUI exited before becoming ready ({process.returncode})\n{last_error}")
        try:
            request_json(base_url + "system_stats")
            return
        except (OSError, urllib.error.URLError, TimeoutError) as exc:
            last_error = str(exc)
            time.sleep(0.25)
    raise TimeoutError(f"ComfyUI did not become ready: {last_error}")


def submit_and_wait(base_url: str, prompt: dict, label: str) -> tuple[dict, dict]:
    response = request_json(base_url + "prompt", method="POST", body={"prompt": prompt})
    prompt_id = response.get("prompt_id")
    if not isinstance(prompt_id, str):
        raise RuntimeError(f"{label} prompt rejected: {response}")
    deadline = time.monotonic() + 60
    while time.monotonic() < deadline:
        history = request_json(base_url + "history/" + prompt_id)
        entry = history.get(prompt_id)
        if entry is not None:
            status = entry.get("status", {}).get("status_str")
            if status != "success":
                raise RuntimeError(f"{label} failed: {json.dumps(entry, ensure_ascii=False)}")
            return entry, response
        time.sleep(0.2)
    raise TimeoutError(f"{label} did not complete: {prompt_id}")


def output_path(root: Path, entry: dict, node_id: str) -> Path:
    image = entry["outputs"][node_id]["images"][0]
    if image.get("type") != "output":
        raise RuntimeError(f"unexpected output type: {image}")
    subfolder = image.get("subfolder", "")
    path = root / "output" / subfolder / image["filename"]
    path = path.resolve()
    output_root = (root / "output").resolve()
    if output_root not in path.parents:
        raise RuntimeError(f"output escaped isolated directory: {path}")
    if not path.is_file():
        raise FileNotFoundError(path)
    return path


def make_png(path: Path, color: tuple[int, int, int]) -> None:
    image = Image.new("RGB", (8, 6), color)
    image.putpixel((1, 1), (255, 255, 255))
    image.putpixel((6, 4), (0, 0, 0))
    image.save(path, format="PNG")


def run(root: Path, bundle: Path, python: Path, port: int | None) -> dict:
    root = root.resolve()
    bundle = bundle.resolve()
    python = python.resolve()
    if not (bundle / "__init__.py").is_file() or not (bundle / "nodes.py").is_file():
        raise FileNotFoundError(f"material bundle is incomplete: {bundle}")
    locale_path = bundle / "locales" / "zh" / "nodeDefs.json"
    locale = json.loads(locale_path.read_text(encoding="utf-8"))["ChuangJieMaterialImage"]
    locale_input = locale.get("inputs", {}).get("material_id", {}).get("name")
    locale_outputs = locale.get("outputs", {})
    if (locale.get("display_name") != "创界加载素材图像" or locale_input != "素材 ID"
            or locale_outputs.get("0", {}).get("name") != "图像"
            or locale_outputs.get("1", {}).get("name") != "遮罩"):
        raise AssertionError(f"Chinese node labels are incomplete: {locale}")
    if not (python.is_file() and (root / "ComfyUI" / "main.py").is_file()):
        raise FileNotFoundError(f"isolated ComfyUI or Python is missing under {root}")
    for name in ("input", "output", "temp", "user"):
        (root / name).mkdir(parents=True, exist_ok=True)
    library = root / "material-node-acceptance" / "image_library"
    library.mkdir(parents=True, exist_ok=True)
    source = library / "acceptance-source.png"
    make_png(source, (38, 119, 178))
    source_digest = sha256(source)
    (library / ".library.json").write_text(json.dumps({
        "version": 1,
        "categories": [{"id": "acceptance", "name": "验收", "parent": "root"}],
        "materials": [{"id": "acceptance-material", "name": "隔离验收素材", "categoryId": "acceptance", "note": "", "cover": source.name, "updatedAt": "acceptance"}],
    }, ensure_ascii=False, indent=2), encoding="utf-8")
    config = root / "material-node-acceptance" / "extra-model-paths.yaml"
    config.write_text(
        "chuangjie_launcher_nodes:\n  custom_nodes: " + json.dumps(str(bundle), ensure_ascii=False) + "\n",
        encoding="utf-8",
    )
    input_dir = root / "input"
    before_input = sorted(p.relative_to(input_dir).as_posix() for p in input_dir.rglob("*") if p.is_file())
    chosen_port = port or 0
    if chosen_port == 0:
        import socket
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            chosen_port = sock.getsockname()[1]
    base_url = f"http://127.0.0.1:{chosen_port}/"
    log_path = root / "material-node-acceptance" / "comfyui.log"
    log_path.parent.mkdir(parents=True, exist_ok=True)
    env = {**os.environ, "CHUANGJIE_IMAGE_LIBRARY": str(library), "PYTHONIOENCODING": "utf-8", "PYTHONUNBUFFERED": "1", "PYTHONDONTWRITEBYTECODE": "1"}
    args = [str(python), "-u", "main.py", "--disable-auto-launch", "--listen", "127.0.0.1", "--port", str(chosen_port), "--cpu", "--disable-api-nodes", "--database-url", "sqlite:///:memory:", "--user-directory", str(root / "user"), "--input-directory", str(input_dir), "--output-directory", str(root / "output"), "--temp-directory", str(root / "temp"), "--extra-model-paths-config", str(config)]
    process = subprocess.Popen(args, cwd=root / "ComfyUI", env=env, stdout=log_path.open("w", encoding="utf-8"), stderr=subprocess.STDOUT, text=True)
    try:
        wait_for_server(base_url, process)
        object_info = request_json(base_url + "object_info/ChuangJieMaterialImage")
        node_info = object_info.get("ChuangJieMaterialImage")
        if not isinstance(node_info, dict):
            raise AssertionError("ChuangJieMaterialImage is not registered")
        required = node_info.get("input", {}).get("required", {})
        if "material_id" not in required or "acceptance-material" not in required["material_id"][0]:
            raise AssertionError(f"material ID missing from object_info: {node_info}")
        display_name = node_info.get("display_name") or node_info.get("display") or ""
        if display_name != locale["display_name"]:
            raise AssertionError(f"runtime node title differs from Chinese definition: {display_name}")
        if node_info.get("output_name") != ["图像", "遮罩"]:
            raise AssertionError(f"runtime outputs are not Chinese: {node_info.get('output_name')}")
        material_prompt = {
            "1": {"class_type": "ChuangJieMaterialImage", "inputs": {"material_id": "acceptance-material"}},
            "2": {"class_type": "SaveImage", "inputs": {"images": ["1", 0], "filename_prefix": "material-node-acceptance"}},
        }
        material_entry, _ = submit_and_wait(base_url, material_prompt, "material node")
        material_output = output_path(root, material_entry, "2")
        native_source = input_dir / "native-loadimage.png"
        make_png(native_source, (180, 83, 32))
        native_prompt = {
            "1": {"class_type": "LoadImage", "inputs": {"image": native_source.name, "upload": "image"}},
            "2": {"class_type": "SaveImage", "inputs": {"images": ["1", 0], "filename_prefix": "native-loadimage-acceptance"}},
        }
        native_entry, _ = submit_and_wait(base_url, native_prompt, "native LoadImage")
        native_output = output_path(root, native_entry, "2")
        with Image.open(source) as expected, Image.open(material_output) as actual:
            expected.load(); actual.load()
            if expected.convert("RGB").tobytes() != actual.convert("RGB").tobytes():
                raise AssertionError("material output pixels differ from source")
        with Image.open(native_source) as expected, Image.open(native_output) as actual:
            expected.load(); actual.load()
            if expected.convert("RGB").tobytes() != actual.convert("RGB").tobytes():
                raise AssertionError("native LoadImage output pixels differ from input")
        after_input = sorted(p.relative_to(input_dir).as_posix() for p in input_dir.rglob("*") if p.is_file())
        material_hashes_in_input = [sha256(p) for p in input_dir.rglob("*") if p.is_file() and sha256(p) == source_digest]
        if material_hashes_in_input:
            raise AssertionError("material source was copied into ComfyUI/input")
        source_digest_after = sha256(source)
        if source_digest_after != source_digest:
            raise AssertionError("source material changed during execution")
        result = {
            "passed": True,
            "root": str(root),
            "bundle": str(bundle),
            "port": chosen_port,
            "node": "ChuangJieMaterialImage",
            "display_name": display_name,
            "material_id": "acceptance-material",
            "source": str(source),
            "source_sha256": source_digest,
            "source_sha256_after": source_digest_after,
            "material_output": str(material_output),
            "material_output_sha256": sha256(material_output),
            "native_input": str(native_source),
            "native_output": str(native_output),
            "native_output_sha256": sha256(native_output),
            "input_files_before": before_input,
            "input_files_after": after_input,
            "material_source_in_input": False,
            "object_info": node_info,
        }
        (root / "material-node-acceptance" / "result.json").write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding="utf-8")
        return result
    except Exception:
        (root / "material-node-acceptance" / "failed-source-sha256.txt").write_text(source_digest, encoding="utf-8")
        raise
    finally:
        process.terminate()
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait(timeout=10)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--bundle", type=Path, required=True)
    parser.add_argument("--python", type=Path, required=True)
    parser.add_argument("--port", type=int)
    args = parser.parse_args()
    result = run(args.root, args.bundle, args.python, args.port)
    print(json.dumps(result, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
