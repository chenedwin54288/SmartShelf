import argparse
import os
import shutil
import subprocess
import tempfile
import zipfile
from pathlib import Path

SKETCH_NAME = "SmartShelfWokwi"
BOARD = "esp32:esp32:XIAO_ESP32S3:USBMode=hwcdc,CDCOnBoot=default"
SHARED_SOURCES = (
    "RowApp.cpp", "RowApp.h", "RowController.cpp", "RowController.h",
    "RowStrategy.cpp", "RowStrategy.h", "RowTypes.h", "RowSleep.h", "RowSelection.h",
    "RowVision.h", "RowSync.h", "RowPhoto.h", "RowMode.h", "RowDetection.h",
)
BENCH_SOURCES = (f"{SKETCH_NAME}.ino", "BenchVision.cpp", "BenchVision.h", "OfflineSync.cpp")
ARTIFACTS = (f"{SKETCH_NAME}.ino.merged.bin", f"{SKETCH_NAME}.ino.elf")


def main():
    parser = argparse.ArgumentParser(description="Build the SmartShelf Wokwi firmware.")
    parser.add_argument("--arduino-cli", default="arduino-cli", help="Arduino CLI executable or path")
    parser.add_argument("--config-file", type=Path, help="Arduino CLI configuration file")
    args = parser.parse_args()

    project = Path(__file__).resolve().parent
    firmware = project.parent / "SmartShelfRow"
    build = project / "build"
    build.mkdir(exist_ok=True)

    uses_windows_cli = os.name != "nt" and args.arduino_cli.lower().endswith(".exe")

    def cli_path(path):
        if uses_windows_cli:
            return subprocess.check_output(["wslpath", "-w", str(path)], text=True).strip()
        return str(path)

    try:
        with tempfile.TemporaryDirectory(prefix="sketch-", dir=build) as work:
            work = Path(work)
            sketch = work / SKETCH_NAME
            sketch.mkdir()
            for name in SHARED_SOURCES:
                shutil.copy2(firmware / name, sketch / name)
            for name in BENCH_SOURCES:
                shutil.copy2(project / name, sketch / name)

            # Use the same pinned HX711 version as the physical build.
            libraries = work / "libraries"
            with zipfile.ZipFile(project.parent / "libraries" / "HX711_Arduino_Library-0.7.5.zip") as archive:
                archive.extractall(libraries)
            output = work / "firmware"
            command = [args.arduino_cli]
            if args.config_file:
                command.extend(["--config-file", cli_path(args.config_file.expanduser().resolve())])
            command.extend([
                "compile", "--fqbn", BOARD, "--build-path", cli_path(output),
                "--libraries", cli_path(libraries), "--export-binaries=false", cli_path(sketch),
            ])
            subprocess.run(command, check=True)

            for name in ARTIFACTS:
                if not (output / name).is_file():
                    raise SystemExit(f"Arduino CLI did not produce {name}.")
            for name in ARTIFACTS:
                (output / name).replace(build / name)
    except FileNotFoundError as error:
        raise SystemExit(str(error)) from None
    except subprocess.CalledProcessError as error:
        raise SystemExit(error.returncode) from None

    print(f"Wokwi firmware is ready in {build}")


if __name__ == "__main__":
    main()
