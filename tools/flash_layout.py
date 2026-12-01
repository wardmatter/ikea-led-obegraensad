"""Keep upload and combined images consistent with the factory partition."""
Import("env")


def fix_upload_layout(source, target, env):
    # The pinned platform only derives the app offset from ota_0 partitions.
    # Our factory app is at 0x20000. Never write the default OTA initializer
    # at 0xe000: that address belongs to our larger NVS partition.
    env.Replace(ESP32_APP_OFFSET="0x20000")
    flags = list(env.get("UPLOADERFLAGS", []))
    index = 0
    while index + 1 < len(flags):
        if str(flags[index + 1]).endswith("boot_app0.bin"):
            del flags[index:index + 2]
        else:
            index += 1
    env.Replace(UPLOADERFLAGS=flags)
    images = [(offset, path) for offset, path in env.get("FLASH_EXTRA_IMAGES", [])
              if not str(path).endswith("boot_app0.bin")]
    env.Replace(FLASH_EXTRA_IMAGES=images)


env.AddPreAction("upload", fix_upload_layout)
env.AddPreAction("$BUILD_DIR/${PROGNAME}.bin", fix_upload_layout)
