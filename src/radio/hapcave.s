; hapcave.s - the HD Haptics cave (nasm -f bin). Its bytes are HAP_TPL in game.c; tests/haptics.c runs them on the PC
; and checks they match this file when nasm is installed. Copyright (C) 2026 hadobedo. GPL-3.0-or-later.
;
; Reached from the game's call to sceAudioOut2PortSetAttributes for the PadHaptics port (VA 0x87876A3, in the audio
; device's submit, vtable 0xA795D20 +0x88 = 0x87870B0), with that call's arguments: rdi = the port, rsi = attributes
; {u32 id, u64 value pointer, u64 size} x edx. Attribute 0 is the PCM: id 0, size 8, the value is the pointer to the
; grain (256 frames of interleaved stereo float, already clamped to -1..1 by the game). It adds our ring's next grain
; into it, then jumps to the original with the arguments as they came.
;
; The ring is in the game's writable memory (phoned's data space), never in this block (code is execute-only):
;   +0x00 u32 on (HAP_MAGIC: mix; anything else: pass through)   +0x04 u32 write position (frames, FruityMusic)
;   +0x08 u32 read position (frames, this cave)   +0x0C calls   +0x10 grains mixed   +0x14 grains with too little queued
;   +0x18 calls whose attributes weren't a PCM pointer   +0x1C u32 the game's own peak (|sample| as float bits, held)
;   +0x20 u64 last port   +0x28 u64 last PCM pointer   +0x30 u32 last attribute count   +0x40 float[2048] mono, ours
; Mix: out = g + o * (1 - |g|), then clamped to -1..1. The game's own waveform g is never cut or distorted: ours only
; uses the headroom it leaves, so the sum can't clip. Less than a grain queued, or more than the ring holds (stale):
; the grain goes out untouched and the read position stays.
BITS 64
RING   equ 0x1111111111111111      ; filled in by hap_code
ORIG   equ 0x2222222222222222      ; the original call's target (the import's stub)
MAGIC  equ 0x31504148              ; "HAP1"
NF     equ 2048                    ; ring frames (a power of two)
GRAIN  equ 256

    push rdi
    push rsi
    push rdx
    mov r8, RING
    inc dword [r8 + 0x0C]
    mov [r8 + 0x20], rdi
    mov [r8 + 0x30], edx
    test edx, edx
    jz .bad
    cmp dword [rsi], 0             ; attribute 0: the PCM
    jne .bad
    cmp qword [rsi + 0x10], 8
    jne .bad
    mov rax, [rsi + 8]
    test rax, rax
    jz .bad
    mov r9, [rax]                  ; the grain
    test r9, r9
    jz .bad
    mov [r8 + 0x28], r9
    xor ecx, ecx                   ; the game's peak (diagnostics: is GTA sending haptics at all)
    mov r10d, [r8 + 0x1C]
.peak:
    mov eax, [r9 + rcx * 4]
    and eax, 0x7FFFFFFF
    cmp eax, r10d
    cmova r10d, eax
    inc ecx
    cmp ecx, 2 * GRAIN
    jb .peak
    mov [r8 + 0x1C], r10d
    cmp dword [r8], MAGIC
    jne .pass
    mov ecx, [r8 + 8]              ; read position
    mov eax, [r8 + 4]
    sub eax, ecx                   ; queued
    cmp eax, GRAIN
    jb .empty
    cmp eax, NF
    ja .empty
    mov eax, 0x3F800000            ; 1.0
    vmovd xmm4, eax
    mov eax, 0xBF800000            ; -1.0
    vmovd xmm3, eax
    mov eax, 0x7FFFFFFF            ; |x|
    vmovd xmm5, eax
    xor r11d, r11d
.mix:
    lea eax, [rcx + r11]
    and eax, NF - 1
    vmovss xmm0, [r8 + 0x40 + rax * 4]
    vmovss xmm1, [r9 + r11 * 8]    ; left
    vandps xmm2, xmm1, xmm5
    vsubss xmm2, xmm4, xmm2
    vmulss xmm2, xmm2, xmm0
    vaddss xmm2, xmm2, xmm1
    vminss xmm2, xmm2, xmm4
    vmaxss xmm2, xmm2, xmm3
    vmovss [r9 + r11 * 8], xmm2
    vmovss xmm1, [r9 + r11 * 8 + 4]   ; right
    vandps xmm2, xmm1, xmm5
    vsubss xmm2, xmm4, xmm2
    vmulss xmm2, xmm2, xmm0
    vaddss xmm2, xmm2, xmm1
    vminss xmm2, xmm2, xmm4
    vmaxss xmm2, xmm2, xmm3
    vmovss [r9 + r11 * 8 + 4], xmm2
    inc r11d
    cmp r11d, GRAIN
    jb .mix
    add ecx, GRAIN
    mov [r8 + 8], ecx
    inc dword [r8 + 0x10]
    jmp .pass
.empty:
    inc dword [r8 + 0x14]
    jmp .pass
.bad:
    inc dword [r8 + 0x18]
.pass:
    pop rdx
    pop rsi
    pop rdi
    mov rax, ORIG
    jmp rax
