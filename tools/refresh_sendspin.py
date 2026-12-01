"""Update the vendored Sendspin client from GitHub, then apply lamp-specific fixes."""

import json
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
VENDOR = ROOT / "lib" / "Sendspin"
URL = "https://github.com/Sendspin/sendspin-cpp.git"


def git(*args: str, cwd: Path | None = None) -> str:
    return subprocess.check_output(["git", *args], cwd=cwd, text=True).strip()


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="obegraensad-sendspin-") as temp:
        checkout = Path(temp) / "upstream"
        git("clone", "--depth", "1", "--branch", "main", URL, str(checkout))
        revision = git("rev-parse", "HEAD", cwd=checkout)
        git("apply", str(ROOT / "tools/patches/sendspin-c6.patch"), cwd=checkout)
        definitions = (checkout / "cmake/sources.cmake").read_text()
        sources = []
        for group in ("CORE", "ESP", "VISUALIZER"):
            block = re.search(rf"set\(SENDSPIN_{group}_SOURCES\s+(.*?)^\s*\)", definitions, re.S | re.M)
            if not block:
                raise ValueError(f"Upstream source list for {group} has changed")
            paths = re.findall(r"\$\{BASE_DIR\}/src/(\S+\.cpp)", block[1])
            if not paths or any(not (checkout / "src" / name).is_file() for name in paths):
                raise ValueError(f"Invalid upstream source list for {group}")
            sources.extend(paths)
        manifest_path = VENDOR / "library.json"
        manifest = json.loads(manifest_path.read_text())
        manifest["build"]["srcFilter"] = ["-<*>", *(f"+<{p}>" for p in dict.fromkeys(sources))]
        for directory in ("include", "src"):
            shutil.rmtree(VENDOR / directory)
            shutil.copytree(checkout / directory, VENDOR / directory)
        shutil.copyfile(checkout / "LICENSE", VENDOR / "LICENSE")
        manifest_path.write_text(json.dumps(manifest, indent=2) + "\n")
        notes = VENDOR / "UPSTREAM.md"
        notes.write_text(re.sub(r"^Commit: .*", f"Commit: {revision}", notes.read_text(), flags=re.M))
        print(f"Sendspin upstream main: {revision}")


if __name__ == "__main__":
    main()
