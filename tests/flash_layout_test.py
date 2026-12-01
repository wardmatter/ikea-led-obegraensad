"""Verify the uploader uses the same application address as the partition table."""
import csv
from pathlib import Path
import runpy
import unittest

ROOT = Path(__file__).resolve().parents[1]


class Environment(dict):
    def Replace(self, **values):
        self.update(values)

    def AddPreAction(self, target, callback):
        self.callback = callback


class UploadLayoutTest(unittest.TestCase):
    def test_factory_upload_does_not_overlap_nvs(self):
        flags = ["--chip", "esp32c6", "write-flash", "0x0", "bootloader.bin",
                 "0x8000", "partitions.bin", "0xe000", "/sdk/boot_app0.bin"]
        for suffix in [[], ["--flash-size", "4MB"]]:
            env = Environment(UPLOADERFLAGS=flags + suffix,
                              FLASH_EXTRA_IMAGES=[("0x0", "bootloader.bin"),
                                                  ("0x8000", "partitions.bin"),
                                                  ("0xe000", "/sdk/boot_app0.bin")])
            runpy.run_path(str(ROOT / "tools/flash_layout.py"),
                           init_globals={"env": env, "Import": lambda _: None})
            env.callback([], [], env)
            rows = list(csv.reader(line for line in (ROOT / "partitions.csv").read_text().splitlines()
                                   if line.strip() and not line.startswith("#")))
            app = next(row for row in rows if row[1].strip() == "app")
            self.assertEqual(int(env["ESP32_APP_OFFSET"], 0), int(app[3].strip(), 0))
            self.assertEqual(env["UPLOADERFLAGS"], flags[:-2] + suffix)
            self.assertEqual(env["FLASH_EXTRA_IMAGES"],
                             [("0x0", "bootloader.bin"), ("0x8000", "partitions.bin")])


if __name__ == "__main__":
    unittest.main()
