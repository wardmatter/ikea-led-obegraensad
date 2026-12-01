"""Verify the PlatformIO factory image before publishing it to ESP Launchpad."""

import shutil
import sys
from pathlib import Path


def package(build: Path, output: Path) -> None:
    factory = build / "firmware.factory.bin"
    image = factory.read_bytes()
    if len(image) > 4 * 1024 * 1024:
        raise ValueError("Factory image exceeds the XIAO's 4 MB flash")

    # The pinned build merges these components into a raw image written at 0.
    # esptool may normalize the bootloader header, so verify its magic only.
    if image[:1] != b"\xe9":
        raise ValueError("Missing ESP bootloader at 0x0")
    for name, offset in (("partitions.bin", 0x8000), ("firmware.bin", 0x20000)):
        component = (build / name).read_bytes()
        if not component or image[offset:offset + len(component)] != component:
            raise ValueError(f"{name} missing at {offset:#x}")
    if image[0x9000:0x19000] != b"\xff" * 0x10000:
        raise ValueError("Factory image contains unexpected NVS data")

    output.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(factory, output / "obegraensad-xiao-esp32c6-factory.bin")
    shutil.copyfile(build / "firmware.bin", output / "obegraensad-xiao-esp32c6-app.bin")
    shutil.copyfile(Path(__file__).resolve().parents[1] / "web-flash/launchpad.toml",
                    output / "launchpad.toml")


if __name__ == "__main__":
    package(Path(sys.argv[1]), Path(sys.argv[2]))
