#!/usr/bin/env bash
set -Eeuo pipefail
ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT_DIR"

export PATH="$ROOT_DIR/.tools/bin:$PATH"
NASM_BIN="${NASM:-$(command -v nasm || true)}"
[[ -n "$NASM_BIN" ]] || { echo "nasm is required; run scripts/setup_tools.sh first." >&2; exit 1; }
command -v make >/dev/null || { echo "make is required." >&2; exit 1; }
command -v gcc >/dev/null || command -v clang >/dev/null || { echo "GCC or Clang is required." >&2; exit 1; }
JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}"
DEBUG="${DEBUG:-1}"
CC_CMD="${CC:-gcc}"
# The pinned static GDB fallback is old enough to require DWARF 4. Modern
# GDB also reads DWARF 4, so keep debug ELF files portable across both.
if [[ "$DEBUG" == 1 ]]; then CC_CMD+=" -gdwarf-4"; fi

make -j"$JOBS" NASM="$NASM_BIN" DEBUG="$DEBUG" CC="$CC_CMD"

VOLUME="$ROOT_DIR/build/x86_64/volume"
IMAGE="$ROOT_DIR/build/x86_64/aos.img"
PBR="$VOLUME/pbr.bin"
[[ -d "$VOLUME" && -s "$VOLUME/AOSLDR.BIN" && -s "$VOLUME/PBRLDR.BIN" && -s "$VOLUME/INITRD.TAR" ]] || {
    echo "Build output is incomplete: expected AOSLDR.BIN, PBRLDR.BIN and INITRD.TAR in $VOLUME" >&2; exit 1;
}
[[ -s "$PBR" ]] || { echo "Missing volume boot record $PBR" >&2; exit 1; }

WORK="$ROOT_DIR/.tools/work/image"
mkdir -p "$WORK"
cat > "$WORK/hal_mbr.asm" <<'ASM'
BITS 16
ORG 0x0600
start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov si, 0x7C00
    mov di, 0x0600
    mov cx, 256
    cld
    rep movsw
    jmp 0x0000:relocated
relocated:
    mov ss, ax
    mov sp, 0x7C00
    sti
    mov [drive_num], dl
    mov eax, [0x0600 + 440]
    mov [disk_signature], eax
    mov si, 0x07BE
    mov cx, 4
.find_active:
    cmp byte [si], 0x80
    je .found
    add si, 16
    loop .find_active
    jmp .halt
.found:
    mov eax, [si + 8]
    mov [dap_lba], eax
    mov dword [dap_lba + 4], 0
    mov byte [dap], 0x10
    mov byte [dap + 1], 0
    mov word [dap_count], 1
    mov word [dap_offset], 0x7C00
    mov word [dap_segment], 0
    mov si, dap
    mov dl, [drive_num]
    mov ah, 0x42
    int 0x13
    jc .halt
    mov eax, [0x7C1C]
    mov edi, [disk_signature]
    mov dl, [drive_num]
    jmp 0x0000:0x7C00
.halt:
    cli
    hlt
    jmp .halt
drive_num: db 0
disk_signature: dd 0
dap:
    db 0x10, 0
dap_count: dw 0
dap_offset: dw 0
dap_segment: dw 0
dap_lba: dq 0
times 440-($-$$) db 0
ASM
"$NASM_BIN" -f bin "$WORK/hal_mbr.asm" -o "$WORK/hal_mbr.bin"

python3 - "$VOLUME" "$IMAGE" "$PBR" "$WORK/hal_mbr.bin" <<'PY'
from pathlib import Path
import math, os, struct, sys, time

volume = Path(sys.argv[1])
image = Path(sys.argv[2])
pbr_path = Path(sys.argv[3])
mbr_code_path = Path(sys.argv[4])
SECTOR = 512
DISK_SECTORS = 64 * 1024 * 1024 // SECTOR
PART_START = 2048
PART_SECTORS = DISK_SECTORS - PART_START
RESERVED = 32
FATS = 2
SPC = 1
FAT_ENTRIES_PER_SECTOR = SECTOR // 4
fat_sectors = 1
while True:
    clusters = (PART_SECTORS - RESERVED - FATS * fat_sectors) // SPC
    needed = math.ceil((clusters + 2) / FAT_ENTRIES_PER_SECTOR)
    if needed == fat_sectors:
        break
    fat_sectors = needed
clusters = (PART_SECTORS - RESERVED - FATS * fat_sectors) // SPC
if clusters < 65525:
    raise SystemExit(f"FAT32 volume too small by spec ({clusters} data clusters)")
DATA_START = PART_START + RESERVED + FATS * fat_sectors
EOC = 0x0FFFFFFF

class Node:
    def __init__(self, path: Path, parent=None):
        self.path, self.parent = path, parent
        self.name = path.name if parent else ""
        self.is_dir = path.is_dir()
        self.children = []
        self.data = b"" if self.is_dir else path.read_bytes()
        self.cluster = 0
        self.chain = []
        if self.is_dir:
            for entry in sorted(path.iterdir(), key=lambda x: (not x.is_dir(), x.name.casefold())):
                self.children.append(Node(entry, self))

root = Node(volume)
fat = [0] * (clusters + 2)
fat[0], fat[1] = 0x0FFFFFF8, EOC
next_cluster = 3  # cluster 2 is already assigned to the FAT32 root directory

def alloc(count):
    global next_cluster
    if count <= 0:
        return []
    if next_cluster + count > len(fat):
        raise SystemExit("FAT32 volume ran out of clusters")
    result = list(range(next_cluster, next_cluster + count))
    next_cluster += count
    for i, c in enumerate(result):
        fat[c] = result[i + 1] if i + 1 < len(result) else EOC
    return result

def short_name(name, used):
    base, dot, ext = name.rpartition(".")
    if not dot:
        base, ext = name, ""
    clean = lambda s: "".join(ch for ch in s.upper() if ch.isalnum() or ch in "$%'-_@~`!(){}^#&")
    b, e = clean(base), clean(ext)[:3]
    candidate = (b[:8].ljust(8) + e.ljust(3)).encode("ascii", "replace")
    if b and len(b) <= 8 and len(e) <= 3 and name.upper() == (b + ("." + e if e else "")) and candidate not in used:
        used.add(candidate)
        return candidate
    stem = (b or "FILE")[:6]
    n = 1
    while True:
        alias = (f"{stem[:6]}~{n}"[:8].ljust(8) + e.ljust(3)).encode("ascii", "replace")
        if alias not in used:
            used.add(alias)
            return alias
        n += 1

def lfn_checksum(sfn):
    value = 0
    for byte in sfn:
        value = (((value & 1) << 7) | (value >> 1)) + byte
        value &= 0xFF
    return value

def lfn_records(name, sfn):
    if name.upper() == name and len(name.rsplit('.', 1)[0]) <= 8 and ('.' not in name or len(name.rsplit('.',1)[1]) <= 3):
        return []
    units = list(name.encode("utf-16le"))
    chars = [units[i] | (units[i + 1] << 8) for i in range(0, len(units), 2)]
    chars.append(0)
    while len(chars) % 13:
        chars.append(0xFFFF)
    chunks = [chars[i:i + 13] for i in range(0, len(chars), 13)]
    checksum = lfn_checksum(sfn)
    records = []
    for idx in range(len(chunks) - 1, -1, -1):
        order = idx + 1
        if idx == len(chunks) - 1:
            order |= 0x40
        values = chunks[idx]
        record = bytearray(32)
        record[0] = order
        struct.pack_into("<5H", record, 1, *values[0:5])
        record[11] = 0x0F
        record[12] = 0
        record[13] = checksum
        struct.pack_into("<6H", record, 14, *values[5:11])
        struct.pack_into("<H", record, 26, 0)
        struct.pack_into("<2H", record, 28, *values[11:13])
        records.append(bytes(record))
    return records

def dir_record(sfn, attr, cluster=0, size=0):
    r = bytearray(32)
    r[0:11] = sfn
    r[11] = attr
    struct.pack_into("<H", r, 20, (cluster >> 16) & 0xFFFF)
    struct.pack_into("<H", r, 26, cluster & 0xFFFF)
    struct.pack_into("<I", r, 28, size)
    return bytes(r)

# Root is FAT cluster 2; allocate directory/file chains before constructing entries.
root.cluster = 2
root.chain = [2]
fat[2] = EOC

def measure_dir(node):
    used = set()
    entry_count = 0 if node is root else 2
    for child in node.children:
        sfn = short_name(child.name, used)
        child.sfn = sfn
        child.lfn = lfn_records(child.name, sfn)
        entry_count += len(child.lfn) + 1
    byte_count = (entry_count + 1) * 32
    count = max(1, math.ceil(byte_count / (SECTOR * SPC)))
    if node is not root:
        node.chain = alloc(count)
        node.cluster = node.chain[0]
    for child in node.children:
        if child.is_dir:
            measure_dir(child)
        else:
            child.chain = alloc(math.ceil(len(child.data) / (SECTOR * SPC)))
            child.cluster = child.chain[0] if child.chain else 0

measure_dir(root)

def chain_bytes(node):
    return b"".join(struct.pack("<I", x) for x in fat[node.cluster:node.cluster + 1])

def cluster_lba(c):
    return DATA_START + (c - 2) * SPC

def write_chain(f, chain, data):
    if not chain:
        return
    data = data.ljust(len(chain) * SECTOR * SPC, b"\0")
    for i, c in enumerate(chain):
        f.seek(cluster_lba(c) * SECTOR)
        f.write(data[i * SECTOR * SPC:(i + 1) * SECTOR * SPC])

def write_dir(f, node):
    entries = []
    if node is not root:
        dot = b".          "
        dotdot = b"..         "
        entries.append(dir_record(dot, 0x10, node.cluster))
        entries.append(dir_record(dotdot, 0x10, node.parent.cluster if node.parent else root.cluster))
    for child in node.children:
        entries.extend(child.lfn)
        entries.append(dir_record(child.sfn, 0x10 if child.is_dir else 0x20,
                                  child.cluster, 0 if child.is_dir else len(child.data)))
    payload = b"".join(entries) + b"\0" * 32
    write_chain(f, node.chain, payload)
    for child in node.children:
        if child.is_dir:
            write_dir(f, child)
        else:
            write_chain(f, child.chain, child.data)

# FAT32 BPB and boot sector. Keep the filesystem BPB while inserting the project's VBR code.
bpb = bytearray(SECTOR)
bpb[0:3] = b"\xeb\x58\x90"
bpb[3:11] = b"MSWIN4.1"
struct.pack_into("<H", bpb, 11, SECTOR)
bpb[13] = SPC
struct.pack_into("<H", bpb, 14, RESERVED)
bpb[16] = FATS
struct.pack_into("<H", bpb, 17, 0)
struct.pack_into("<H", bpb, 19, 0)
bpb[21] = 0xF8
struct.pack_into("<H", bpb, 22, 0)
struct.pack_into("<HHI", bpb, 24, 63, 255, PART_START)
struct.pack_into("<I", bpb, 32, PART_SECTORS)
struct.pack_into("<I", bpb, 36, fat_sectors)
struct.pack_into("<HHI", bpb, 40, 0, 0, 2)
struct.pack_into("<HH", bpb, 48, 1, 6)
bpb[64:67] = bytes((0x80, 0, 0x29))
struct.pack_into("<I", bpb, 67, 0xA05C2026)
bpb[71:82] = b"AOS SYSTEM "
bpb[82:90] = b"FAT32   "
bpb[510:512] = b"\x55\xaa"
pbr = pbr_path.read_bytes()
if len(pbr) != SECTOR:
    raise SystemExit(f"PBR must be exactly 512 bytes, got {len(pbr)}")
bpb[0:3] = pbr[0:3]
bpb[90:512] = pbr[90:512]

# FAT32 FSInfo sectors and backup BPB are conventional, though the bootloader does not require them.
fsinfo = bytearray(SECTOR)
struct.pack_into("<I", fsinfo, 0, 0x41615252)
struct.pack_into("<I", fsinfo, 484, 0x61417272)
struct.pack_into("<I", fsinfo, 488, max(0, clusters - (next_cluster - 2)))
struct.pack_into("<I", fsinfo, 492, next_cluster)
struct.pack_into("<I", fsinfo, 508, 0xAA550000)

image.parent.mkdir(parents=True, exist_ok=True)
with image.open("wb") as f:
    f.truncate(DISK_SECTORS * SECTOR)
    # MBR boot code, disk signature, active FAT32-LBA partition, and MBR signature.
    mbr = bytearray(SECTOR)
    code = mbr_code_path.read_bytes()
    if len(code) != 440:
        raise SystemExit(f"MBR bootstrap must be 440 bytes, got {len(code)}")
    mbr[:440] = code
    struct.pack_into("<I", mbr, 440, 0xA05C2026)
    struct.pack_into("<H", mbr, 444, 0)
    part = 446
    mbr[part] = 0x80
    mbr[part + 1:part + 4] = b"\xfe\xff\xff"
    mbr[part + 4] = 0x0C
    mbr[part + 5:part + 8] = b"\xfe\xff\xff"
    struct.pack_into("<II", mbr, part + 8, PART_START, PART_SECTORS)
    mbr[510:512] = b"\x55\xaa"
    f.seek(0); f.write(mbr)
    f.seek(PART_START * SECTOR); f.write(bpb)
    f.seek((PART_START + 1) * SECTOR); f.write(fsinfo)
    f.seek((PART_START + 6) * SECTOR); f.write(bpb)
    f.seek((PART_START + 7) * SECTOR); f.write(fsinfo)
    for copy in range(FATS):
        f.seek((PART_START + RESERVED + copy * fat_sectors) * SECTOR)
        packed = struct.pack("<" + "I" * len(fat), *fat)
        f.write(packed)
        remain = fat_sectors * SECTOR - len(packed)
        if remain > 0: f.write(b"\0" * remain)
    write_dir(f, root)

print(f"Created FAT32 image: {image}")
print(f"Disk: {DISK_SECTORS * SECTOR} bytes; partition: LBA {PART_START}+{PART_SECTORS}; FAT32 clusters: {clusters}; FAT sectors: {fat_sectors}")
print(f"Root entries: {', '.join(x.name for x in root.children)}")
PY

printf 'Image ready: %s\n' "$IMAGE"
