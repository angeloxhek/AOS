#!/usr/bin/env bash
set -Eeuo pipefail
ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"
IMAGE="$ROOT_DIR/build/x86_64/aos.img"
QEMU_PORT="${AOS_GDB_PORT:-12345}"
RAM="${AOS_QEMU_RAM:-512M}"
DEBUG=0
SERIAL="stdio"
ACCEL="${AOS_QEMU_ACCEL:-}"

usage() { echo "Usage: $0 [--debug | -s -S] [--serial [FILE|stdio]] [--accel kvm|hvf|whpx|tcg] [QEMU args...]"; }
while (($#)); do
    case "$1" in
        --debug|-s|-S) DEBUG=1; shift ;;
        --serial)
            if (($# > 1)) && [[ "$2" != -* ]]; then SERIAL="$2"; shift 2
            else SERIAL="stdio"; shift; fi ;;
        --serial=*) SERIAL="${1#*=}"; shift ;;
        --accel) (($# > 1)) || { usage >&2; exit 2; }; ACCEL="$2"; shift 2 ;;
        --gdb-port) (($# > 1)) || { usage >&2; exit 2; }; QEMU_PORT="$2"; shift 2 ;;
        --ram) (($# > 1)) || { usage >&2; exit 2; }; RAM="$2"; shift 2 ;;
        --help|-h) usage; exit 0 ;;
        --) shift; break ;;
        *) break ;;
    esac
done
[[ -s "$IMAGE" ]] || { echo "Missing $IMAGE; run scripts/build_image.sh first." >&2; exit 1; }
QEMU="${QEMU:-}"
if [[ -z "$QEMU" ]]; then
    if [[ -x "$ROOT_DIR/.tools/bin/qemu-system-x86_64" ]]; then QEMU="$ROOT_DIR/.tools/bin/qemu-system-x86_64"
    else QEMU="$(command -v qemu-system-x86_64 || true)"; fi
fi
[[ -n "$QEMU" ]] || { echo "qemu-system-x86_64 not found; run scripts/setup_tools.sh." >&2; exit 1; }

if [[ -z "$ACCEL" ]]; then
    case "$(uname -s)" in
        Linux) [[ -e /dev/kvm && -r /dev/kvm && -w /dev/kvm ]] && ACCEL=kvm || ACCEL=tcg ;;
        Darwin) ACCEL=hvf ;;
        MINGW*|MSYS*|CYGWIN*) ACCEL=whpx ;;
        *) ACCEL=tcg ;;
    esac
fi

args=(-machine pc -m "$RAM" -accel "$ACCEL" -drive "file=$IMAGE,format=raw,if=ide" -boot order=c -display none -monitor none -no-reboot -no-shutdown)
if [[ "$SERIAL" == stdio ]]; then args+=(-serial stdio)
else
    serial_path="$SERIAL"
    [[ "$serial_path" == file:* ]] && serial_path="${serial_path#file:}"
    mkdir -p "$(dirname -- "$serial_path")"
    args+=(-serial "file:$serial_path")
fi
if (( DEBUG )); then
    args+=(-gdb "tcp:127.0.0.1:$QEMU_PORT" -S)
    echo "QEMU paused; GDB remote is localhost:$QEMU_PORT. Connect with scripts/debug_gdb.sh."
fi
if (($#)); then args+=("$@"); fi
echo "QEMU=$QEMU accel=$ACCEL image=$IMAGE serial=$SERIAL"
exec "$QEMU" "${args[@]}"
