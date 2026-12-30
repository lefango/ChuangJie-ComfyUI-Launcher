"""Exercise the C++ client with both production scripts in isolated environments."""

from pathlib import Path
import subprocess
import sys


repository = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(repository / "ChuangJie.Launcher.App/bridge/tests"))
import test_lora_bridge
import test_model_bridge


def main():
    service_source, executable = map(Path, sys.argv[1:])
    for scope, module, fixture_class in (
        ("lora", test_lora_bridge, test_lora_bridge.BridgeTests),
        ("model", test_model_bridge, test_model_bridge.ModelBridgeTests),
    ):
        module.SOURCE = service_source.resolve(strict=True)
        fixture = fixture_class()
        try:
            fixture.setUp()
            subprocess.run(
                [str(executable), "--production-bridge", scope, str(fixture.comfy),
                 str(fixture.port), sys.executable, str(module.BRIDGE)],
                check=True, timeout=80,
            )
        finally:
            fixture.doCleanups()


if __name__ == "__main__":
    main()
