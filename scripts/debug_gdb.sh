#!/usr/bin/env bash
set -Eeuo pipefail
ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"
PORT="${AOS_GDB_PORT:-12345}"
GDB="${GDB:-}"
if [[ -z "$GDB" ]]; then
    if [[ -x "$ROOT_DIR/.tools/bin/gdb" ]]; then GDB="$ROOT_DIR/.tools/bin/gdb"
    else GDB="$(command -v gdb || true)"; fi
fi
[[ -n "$GDB" ]] || { echo "gdb not found; run scripts/setup_tools.sh." >&2; exit 1; }
KERNEL="$ROOT_DIR/kernel/debug/aosldr.elf"
[[ -s "$KERNEL" ]] || { echo "Missing debug kernel $KERNEL; build with DEBUG=1." >&2; exit 1; }
WORK="$ROOT_DIR/.tools/work"
mkdir -p "$WORK"
COMMAND_FILE="$WORK/gdb-session.cmd"
: > "$COMMAND_FILE"
printf 'set pagination off\nset confirm off\nset print pretty on\nset breakpoint pending on\nfile "%s"\n' "$KERNEL" >> "$COMMAND_FILE"

add_symbols() {
    local file text_addr quoted
    while IFS= read -r -d '' file; do
        text_addr="$(objdump -h "$file" 2>/dev/null | awk '$2 == ".text" { print "0x" $4; exit }')"
        [[ -n "$text_addr" ]] || continue
        quoted="${file//\\/\\\\}"
        quoted="${quoted//\"/\\\"}"
        printf 'add-symbol-file "%s" %s\n' "$quoted" "$text_addr" >> "$COMMAND_FILE"
    done < <(find "$1" -maxdepth 1 -type f \( -name '*.elf' -o -name '*.ELF' \) -print0 2>/dev/null | sort -z)
}
add_symbols "$ROOT_DIR/initdrivers/debug"
add_symbols "$ROOT_DIR/drivers/debug"
printf 'target remote 127.0.0.1:%s\n' "$PORT" >> "$COMMAND_FILE"
echo "Loading kernel and driver symbols; attaching to QEMU at 127.0.0.1:$PORT"
exec "$GDB" -q -x "$COMMAND_FILE" "$@"
