#!/usr/bin/env bash
set -euo pipefail

usage() {
    cat <<'EOF'
Usage: ./build.sh [XC8_DIR]

Builds main.hex with the MPLAB XC8 compiler.

XC8_DIR is the compiler directory, the one that contains bin/xc8-cc. Without it,
the script uses $XC8_DIR, and then the xc8-cc found in PATH.

The PIC16Fxxx device pack is searched in XC8_DIR/packs and in ~/.mchp_packs.
Set XC8_DFP to the pack's xc8 directory if it is somewhere else.
EOF
}

die() {
    echo "ERROR: $*" >&2
    exit 1
}

if [[ "${1:-}" == -h || "${1:-}" == --help ]]; then
    usage
    exit 0
fi

xc8_dir="${1:-${XC8_DIR:-}}"
if [[ -z "$xc8_dir" ]]; then
    cc_in_path="$(command -v xc8-cc)" || die "xc8-cc not found. Run ./build.sh --help."
    xc8_dir="$(dirname "$(dirname "$(readlink -f "$cc_in_path")")")"
fi
[[ -x "$xc8_dir/bin/xc8-cc" ]] || die "$xc8_dir/bin/xc8-cc does not exist."
xc8_dir="$(cd "$xc8_dir" && pwd)"

dfp="${XC8_DFP:-}"
if [[ -z "$dfp" ]]; then
    for packs in "$HOME/.mchp_packs" "$xc8_dir/packs"; do
        newest="$(find -L "$packs/Microchip/PIC16Fxxx_DFP" -mindepth 2 -maxdepth 2 -name xc8 2>/dev/null | sort -V | tail -1)" || true
        dfp="${newest:-$dfp}"
    done
fi
[[ -d "$dfp" ]] || die "PIC16Fxxx_DFP device pack not found. Run ./build.sh --help."
dfp="$(cd "$dfp" && pwd)"

cd "$(dirname "${BASH_SOURCE[0]}")"
mkdir -p build
"$xc8_dir/bin/xc8-cc" "-mdfp=$dfp" -mcpu=16F877 -O2 -o build/main.elf main.c engine.c gen.S

# XC8 only leaves a note in the listing, but on this chip an overflow corrupts the return addresses.
if grep -q "hardware stack exceeded" build/main.s; then
    die "the call depth exceeds the 8-level hardware stack (see build/main.s)."
fi

cp build/main.hex main.hex
echo "Firmware: $PWD/main.hex"
