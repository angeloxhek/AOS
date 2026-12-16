[BITS 16]
[ORG 0x0000]

start:
	jmp short entry
	db "AOSLDR"
entry:
    cli
    cld
    mov ax, 0x0900
    mov ds, ax
    mov es, ax
    xor ax, ax
    mov ss, ax
    mov sp, 0x7C00
    mov fs, ax
    sti

    mov [DrvNum], dl

    mov eax, [fs:0x7C1C]
    movzx ebx, word [fs:0x7C0E]
    add eax, ebx
    mov [FATStartLBA], eax

    mov ecx, [fs:0x7C24]
    movzx edx, byte [fs:0x7C10]
    xchg eax, ecx
    mul edx
    add eax, ecx
    mov [DataStartLBA], eax

    mov si, FileKernel
    mov bx, 0x1000
    call LoadFAT32File
    cmp eax, 0
    je error_kernel

	mov ax, 0x0900
    mov ds, ax
    mov ax, 0x1000
    mov es, ax
    mov si, SigText
    mov di, 2
    mov cx, 6
    repe cmpsb
    jne error_sig

    mov ax, 0x0900
    mov ds, ax
    mov si, FileInitrd
    mov bx, 0x4000
    call LoadFAT32File
	cmp eax, 0
    je error_initrd
    mov [InitrdSize], eax
	
	xor eax, eax
	mov cx, 1
	push 0
	pop es
	mov bx, 0x6000
	call ReadSectors

	mov eax, [fs:0x7C1C]
	mov ebx, 0x40000
    mov ecx, [cs:InitrdSize]
    mov dl, [cs:DrvNum]
	mov edi, [fs:0x61B8]
    jmp 0x1000:0x0000

error_kernel:
    mov si, MsgNoKernel
    jmp halt_sys
error_sig:
    mov si, MsgBadSig
    jmp halt_sys
error_initrd:
    mov si, MsgNoInitrd
    jmp halt_sys

halt_sys:
    mov ax, 0x0900
    mov ds, ax
    mov ah, 0x0E
.loop:
    lodsb
    or al, al
    jz .done
    int 0x10
    jmp .loop
.done:
    cli
    hlt
    jmp .done

LoadFAT32File:
    push bx
    mov [DestSegment], bx
    mov [FileNamePtr], si

    movzx ecx, byte [fs:0x7C0D]
    test ecx, ecx
    jz .bad_cluster

    mov eax, [fs:0x7C2C]
    mov [Cluster], eax

.search_dir:
    call ClusterToLBA
    movzx cx, byte [fs:0x7C0D]
    
    push 0x6000
    pop es
    
    xor bx, bx
    call ReadSectors

    movzx cx, byte [fs:0x7C0D]
    shl cx, 4
    mov di, 0

.scan:
    push cx
    push di
    mov si, [cs:FileNamePtr]
    mov cx, 11
    rep cmpsb
    pop di
    pop cx
    je .found
    add di, 32
    loop .scan

    call GetNextCluster
    cmp eax, 0x0FFFFFF8
    jb .search_dir
    
    pop bx
    xor eax, eax
    ret

.found:
    mov dx, [es:di + 0x14]
    shl edx, 16
    mov dx, [es:di + 0x1A]
    mov [Cluster], edx
    
    mov eax, [es:di + 0x1C]
    mov [FileSize], eax
    mov [BytesLeft], eax

    // Буфер назначения фиксированного размера: читать больше
    // размера файла в нём нельзя.
    cmp eax, 0x1000
    ja .file_too_big

    movzx ecx, byte [fs:0x7C0D]
    test ecx, ecx
    jz .bad_cluster
    shl ecx, 5
    // Один кластер читается в буфер целиком: если он больше самого
    // буфера, последняя итерация выйдет за его конец.
    cmp ecx, 0x1000
    ja .file_too_big
    mov [ClusterSize], ecx

    mov es, [cs:DestSegment]
    xor bx, bx

.load:
    call ClusterToLBA
    movzx cx, byte [fs:0x7C0D]
    call ReadSectors
    jc .read_error

    movzx ax, byte [fs:0x7C0D]
    shl ax, 5
    mov dx, es
    add dx, ax
    mov es, dx

    // Останавливаемся по концу файла, а не по концу цепочки кластеров:
    // иначе последний кластер читается целиком и перезаписывает память
    // за буфером.
    mov eax, [BytesLeft]
    sub eax, [ClusterSize]
    mov [BytesLeft], eax
    jle .load_done

    call GetNextCluster
    cmp eax, 0x0FFFFFF8
    jb .load

.load_done:
    pop bx
    mov ax, 0x0900
    mov ds, ax
    mov eax, [FileSize]
    ret

.file_too_big:
    pop bx
    xor eax, eax
    ret

.bad_cluster:
    pop bx
    xor eax, eax
    ret

.read_error:
    pop bx
    xor eax, eax
    ret

ClusterToLBA:
    mov eax, [Cluster]
    sub eax, 2
    movzx ecx, byte [fs:0x7C0D]
    mul ecx
    add eax, [cs:DataStartLBA]
    ret

GetNextCluster:
    mov eax, [Cluster]
    shl eax, 2
    mov edx, eax
    shr eax, 9
    add eax, [cs:FATStartLBA]
    and dx, 511

    push es
    push bx
    
    push 0x07E0
    pop es
    
    xor bx, bx
    mov cx, 1
    call ReadSectors
    pop bx
    pop es

    push 0x07E0
    pop gs
    mov si, dx
    mov eax, [gs:si]
    and eax, 0x0FFFFFFF
    mov [Cluster], eax
    ret

ReadSectors:
    pushad
    mov [DAP_LBA_Low], eax
    mov [DAP_Count], cx
    mov [DAP_Seg], es
    mov [DAP_Off], bx
    mov ah, 0x42
    mov dl, [cs:DrvNum]
    mov si, DAP
    int 0x13
    jc .read_error
    popad
    ret

.read_error:
    popad
    mov eax, 0xFFFFFFFF
    ret

SigText      db 'AOSLDR'
FileKernel   db 'AOSLDR  BIN'
FileInitrd   db 'INITRD  TAR'
MsgNoKernel  db 'Kernel missing!', 0
MsgNoInitrd  db 'Initrd missing!', 0
MsgBadSig    db 'Kernel signature invalid!', 0

DrvNum       db 0
Cluster      dd 0
FileNamePtr  dw 0
DestSegment  dw 0
FileSize     dd 0
BytesLeft    dd 0
ClusterSize  dd 0
InitrdSize   dd 0
FATStartLBA  dd 0
DataStartLBA dd 0

DAP:
    db 0x10, 0
DAP_Count dw 0
DAP_Off   dw 0
DAP_Seg   dw 0
DAP_LBA_Low  dd 0
DAP_LBA_High dd 0