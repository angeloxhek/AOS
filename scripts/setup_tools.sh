#!/usr/bin/env bash
set -Eeuo pipefail

ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
TOOLS_DIR="${AOS_TOOLS_DIR:-$ROOT_DIR/.tools}"
BIN_DIR="$TOOLS_DIR/bin"
mkdir -p "$BIN_DIR" "$TOOLS_DIR/cache" "$TOOLS_DIR/work"

have() { command -v "$1" >/dev/null 2>&1; }
fetch() {
    local url=$1 out=$2
    if have curl; then curl -fL --retry 3 --retry-delay 1 "$url" -o "$out"
    elif have wget; then wget -O "$out" "$url"
    else echo "Need curl or wget to download $url" >&2; return 1
    fi
}
need_platform() {
    [[ "$(uname -s)" == Linux && "$(uname -m)" == x86_64 ]] || {
        echo "Automatic portable-tool downloads currently target Linux x86_64; system-installed tools remain supported." >&2
        return 1
    }
}

# Keep the native compiler if available; verify it can emit the project's x86_64 objects.
CC_BIN="${CC:-gcc}"
if ! command -v "$CC_BIN" >/dev/null 2>&1; then
    echo "A host GCC-compatible compiler is required. Install GCC/Clang with the system package manager, then rerun this script." >&2
    echo "No reliable standalone GCC release can replace the host libc/binutils development environment on every platform." >&2
    exit 1
fi
printf 'Compiler: '; "$CC_BIN" --version | head -n 1
printf 'Linker: '; (command -v ld || true)

if ! have nasm && [[ ! -x "$BIN_DIR/nasm" ]]; then
    need_platform
    echo "Installing NASM from the platform-specific npm release package..."
    archive="$TOOLS_DIR/cache/nasm-runtime-linux-x64-3.2.0.tgz"
    fetch "https://registry.npmjs.org/nasm-runtime-linux-x64/-/nasm-runtime-linux-x64-3.2.0.tgz" "$archive"
    mkdir -p "$TOOLS_DIR/work/nasm"
    tar -xzf "$archive" -C "$TOOLS_DIR/work/nasm"
    install -m 0755 "$TOOLS_DIR/work/nasm/package/bin/nasm" "$BIN_DIR/nasm"
    install -m 0755 "$TOOLS_DIR/work/nasm/package/bin/ndisasm" "$BIN_DIR/ndisasm"
fi

if ! have qemu-system-x86_64 && [[ ! -x "$BIN_DIR/qemu-system-x86_64" ]]; then
    need_platform
    echo "Installing the portable QEMU x86_64 runtime..."
    archive="$TOOLS_DIR/cache/qemu-portable-linux-x64-musl-0.2.1.tgz"
    fetch "https://registry.npmjs.org/qemu-portable-linux-x64-musl/-/qemu-portable-linux-x64-musl-0.2.1.tgz" "$archive"
    rm -rf "$TOOLS_DIR/work/qemu" "$TOOLS_DIR/qemu"
    mkdir -p "$TOOLS_DIR/work/qemu"
    tar -xzf "$archive" -C "$TOOLS_DIR/work/qemu"
    mv "$TOOLS_DIR/work/qemu/package" "$TOOLS_DIR/qemu"

    if [[ ! -x "$TOOLS_DIR/musl/lib/ld-musl-x86_64.so.1" ]]; then
        echo "Building the musl loader needed by the portable QEMU package..."
        archive="$TOOLS_DIR/cache/musl-source.tar.gz"
        fetch "https://codeload.github.com/ifduyue/musl/tar.gz/refs/heads/master" "$archive"
        rm -rf "$TOOLS_DIR/work/musl"
        mkdir -p "$TOOLS_DIR/work/musl"
        tar -xzf "$archive" -C "$TOOLS_DIR/work/musl" --strip-components=1
        (
            cd "$TOOLS_DIR/work/musl"
            ./configure --prefix="$TOOLS_DIR/musl" --syslibdir="$TOOLS_DIR/musl/lib"
            make -j"$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)"
            make install
        )
    fi
    cat > "$BIN_DIR/qemu-system-x86_64" <<'WRAPPER'
#!/usr/bin/env bash
set -e
HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
exec "$HERE/musl/lib/ld-musl-x86_64.so.1" \
  --library-path "$HERE/qemu/lib" \
  "$HERE/qemu/bin/qemu-system-x86_64" \
  -L "$HERE/qemu/share/qemu" "$@"
WRAPPER
    chmod 0755 "$BIN_DIR/qemu-system-x86_64"
fi

if ! have gdb && [[ ! -x "$BIN_DIR/gdb" ]]; then
    need_platform
    echo "Installing a statically linked x86_64 GDB build..."
    archive="$TOOLS_DIR/cache/gdb-static-49fc60e682601d2c48ed22a8078509bc4b440ffb.tar.gz"
    fetch "https://codeload.github.com/hugsy/gdb-static/tar.gz/49fc60e682601d2c48ed22a8078509bc4b440ffb" "$archive"
    rm -rf "$TOOLS_DIR/work/gdb"
    mkdir -p "$TOOLS_DIR/work/gdb"
    tar -xzf "$archive" -C "$TOOLS_DIR/work/gdb"
    gdb_file="$(find "$TOOLS_DIR/work/gdb" -type f -name 'gdb-*-x64' -print -quit)"
    [[ -n "$gdb_file" ]] || { echo "The pinned GDB archive did not contain an x64 binary." >&2; exit 1; }
    install -m 0755 "$gdb_file" "$BIN_DIR/gdb"
fi

# This project uses an in-tree Python FAT32 writer, so external mkfs.fat/mtools
# are optional. Report system availability and never make image creation depend on them.
if have mkfs.fat || have mkfs.vfat; then
    echo "FAT formatter: $(command -v mkfs.fat || command -v mkfs.vfat)"
else
    echo "FAT formatter: not installed; scripts/build_image.sh uses the bundled pure-Python FAT32 writer."
fi
if have mcopy; then echo "mtools: $(command -v mcopy)"; else echo "mtools: optional; Python writer is used for file injection."; fi

for tool in nasm qemu-system-x86_64 gdb; do
    if [[ -x "$BIN_DIR/$tool" ]]; then resolved="$BIN_DIR/$tool"
    else resolved="$(command -v "$tool" || true)"; fi
    [[ -n "$resolved" ]] || { echo "Required tool unavailable: $tool" >&2; exit 1; }
    printf '%-24s %s\n' "$tool" "$resolved"
done

if ! have objcopy || ! have ld || ! have ar; then
    echo "GNU binutils (ld, ar, objcopy) are required; install them with the host package manager." >&2
    exit 1
fi
printf 'Ready: export PATH=%q:%s\n' "$BIN_DIR" "$PATH"
