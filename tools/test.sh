#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
bin=$(mktemp /tmp/obegraensad-test.XXXXXX)
trap 'rm -f "$bin"' EXIT
c++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -Iinclude src/ui.cpp tests/core_test.cpp -o "$bin"
"$bin" "$@"
python3 tests/flash_layout_test.py
c++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -Iinclude src/ui.cpp src/starfield.cpp tests/starfield_test.cpp -o "$bin"
"$bin" "$@"
