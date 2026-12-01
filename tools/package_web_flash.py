"""Verify the PlatformIO factory image before publishing it to ESP Launchpad."""

import shutil
import sys
import struct
from pathlib import Path


def package(build: Path, output: Path, target: str = "esp32-c6") -> None:
    flash_size, boot_offset, chip_id = {
        "esp32-c6": (4 * 1024 * 1024, 0, 13),
        "esp32-c5": (8 * 1024 * 1024, 0x2000, 23),
    }[target]
    factory = build / "firmware.factory.bin"
    image = factory.read_bytes()
    if len(image) > flash_size:
        raise ValueError("Factory image exceeds the target flash capacity")

    # The pinned build merges these components into a raw image written at 0.
    # esptool may normalize the bootloader header, so verify its magic only.
    for offset in (boot_offset, 0x20000):
        if image[offset:offset + 1] != b"\xe9" or int.from_bytes(image[offset + 12:offset + 14], "little") != chip_id:
            raise ValueError(f"Missing {target} executable at {offset:#x}")
    for name, offset in (("partitions.bin", 0x8000), ("firmware.bin", 0x20000)):
        component = (build / name).read_bytes()
        if not component or image[offset:offset + len(component)] != component:
            raise ValueError(f"{name} missing at {offset:#x}")
    if image[0x9000:0x19000] != b"\xff" * 0x10000:
        raise ValueError("Factory image contains unexpected NVS data")

    if target == "esp32-c5":
        table = image[0x8000:0x9000]
        entries = {}
        for start in range(0, len(table), 32):
            magic, kind, subtype, address, size = struct.unpack_from("<HBBII", table, start)
            if magic != 0x50AA:
                break
            entries[kind, subtype] = (address, size)
        if (entries.get((1, 0)) != (0x1A000, 0x2000) or
            entries.get((0, 0x10)) != (0x20000, 0x3E0000) or
            entries.get((0, 0x11)) != (0x400000, 0x3E0000) or
            image[0x1A000:0x1C000] != b"\xff" * 0x2000 or
            (build / "firmware.bin").stat().st_size > 0x3E0000):
            raise ValueError("Invalid C5 OTA slot layout or nonempty OTA metadata")

    output.mkdir(parents=True, exist_ok=True)
    stem = f"obegraensad-xiao-{target.replace('-', '')}"
    shutil.copyfile(factory, output / f"{stem}-factory.bin")
    shutil.copyfile(build / "firmware.bin", output / f"{stem}-app.bin")
    shutil.copyfile(Path(__file__).resolve().parents[1] / "web-flash/launchpad.toml",
                    output / "launchpad.toml")


if __name__ == "__main__":
    package(Path(sys.argv[1]), Path(sys.argv[2]), *sys.argv[3:])
