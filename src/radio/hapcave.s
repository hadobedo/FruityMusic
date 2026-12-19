; hapcave.s - the HD Haptics and controller speaker cave (nasm -f bin). Its bytes are HAP_TPL in game.c; tests/haptics.c
; runs them on the PC and checks they match this file when nasm is installed. Copyright (C) 2026 hadobedo.
; GPL-3.0-or-later.
;
; The game's import slot for sceAudioOut2PortSetAttributes (GOT 0xA7EA540) points here instead of at the library: every
; call in the game comes through, with its arguments (rdi = the port, rsi = attributes {u32 id, u64 value pointer, u64
; size} x edx) and its return address, and leaves through ORIG (the library's function) exactly as it came. Attribute 0
; is the PCM: id 0, size 8, the value is the pointer to the grain. The audio device's submit (0x87870B0) hands over, in
; one pass per grain: the pad speaker port (dev +0x3CF08, 256 mono floats) and then the PadHaptics port (dev +0x3CF30,
; 256 interleaved stereo floats). The port copies the grain when it is handed over, so ours goes in here, before that:
;   - the pad speaker (+0x34 = SMAGIC): the speaker ring at the read position, then "pending" (the haptics move it on)
;   - PadHaptics (+0x00 = MAGIC): the haptics ring at the same read position, then the read position moves on a grain
; So the controller's speaker and actuators get the same moment of the music in the same pass. A pass with no haptics
; call (no haptics port) moves the read position on at the next speaker call instead. Any other port: straight through.
;
; The ring is in the game's writable memory (phoned's data space), never in this block (code is execute-only):
;   +0x00 u32 haptics on (MAGIC)   +0x04 u32 write position (frames, FruityMusic)   +0x08 u32 read position (this cave)
;   +0x0C haptics calls   +0x10 haptics grains mixed   +0x14 grains with too little queued   +0x18 haptics calls whose
;   attributes weren't a PCM pointer   +0x1C u32 the game's own haptics peak (|sample| as float bits, held)
;   +0x20 u64 last haptics port   +0x28 u64 last haptics PCM pointer   +0x30 u32 its attribute count
;   +0x34 u32 speaker on (SMAGIC)   +0x38 speaker grains mixed   +0x3C speaker grains with too little queued
;   +0x40 u32 pending (the speaker took this pass's grain)   +0x44 speaker calls   +0x48 speaker calls not a PCM pointer
;   +0x50 u64 last speaker PCM pointer   +0x80 float[2048] the haptics (mono, both actuators)   +0x2080 float[2048] the speaker
; Mix: out = g + o * (1 - |g|), then clamped to -1..1. The game's own waveform g is never cut or distorted: ours only
; uses the headroom it leaves. Less than a grain queued, or more than the ring holds (stale): untouched, the read
; position stays.
BITS 64
RING   equ 0x1111111111111111      ; filled in by hap_code: the ring
ORIG   equ 0x2222222222222222      ; the library's sceAudioOut2PortSetAttributes
DEVP   equ 0x3333333333333333      ; where the game keeps its audio device pointer (0xEBBB860)
MAGIC  equ 0x31504148              ; "HAP1"
SMAGIC equ 0x314B5053              ; "SPK1"
NF     equ 2048                    ; ring frames (a power of two)
GRAIN  equ 256
HV     equ 0x80                    ; the haptics' samples
SV     equ 0x80 + NF * 4           ; the speaker's samples
DEV_SPKPORT equ 0x3CF08
DEV_HAPPORT equ 0x3CF30

    mov r8, RING
    mov rax, DEVP
    mov rax, [rax]                 ; the audio device
    test rax, rax
    jz .go
    cmp rdi, -1
    je .go
    cmp rdi, [rax + DEV_HAPPORT]
    je .hap
    cmp rdi, [rax + DEV_SPKPORT]
    je .spk
.go:
    mov rax, ORIG
    jmp rax

; the grain from the attributes: r9, or 0 (rsi / edx untouched)
.pcm:
    xor r9d, r9d
    test edx, edx
    jz .pcmx
    cmp dword [rsi], 0             ; attribute 0: the PCM
    jne .pcmx
    cmp qword [rsi + 0x10], 8
    jne .pcmx
    mov rax, [rsi + 8]
    test rax, rax
    jz .pcmx
    mov r9, [rax]
.pcmx:
    ret

; xmm3 = -1, xmm4 = 1, xmm5 = |x| mask
.consts:
    mov eax, 0x3F800000
    vmovd xmm4, eax
    mov eax, 0xBF800000
    vmovd xmm3, eax
    mov eax, 0x7FFFFFFF
    vmovd xmm5, eax
    ret

; queued at the read position: CF clear and ecx = the read position when there's a grain and the ring isn't stale
.queued:
    mov ecx, [r8 + 8]
    mov eax, [r8 + 4]
    sub eax, ecx
    cmp eax, GRAIN
    jb .qno
    cmp eax, NF
    ja .qno
    clc
    ret
.qno:
    stc
    ret

.spk:
    cmp dword [r8 + 0x34], SMAGIC
    jne .go
    inc dword [r8 + 0x44]
    call .pcm
    test r9, r9
    jz .sbad
    mov [r8 + 0x50], r9
    cmp dword [r8 + 0x40], 0       ; the last pass had no haptics call: on a grain first
    je .s1
    add dword [r8 + 8], GRAIN
    mov dword [r8 + 0x40], 0
.s1:
    call .queued
    jc .sempty
    call .consts
    xor r11d, r11d
.smix:
    lea eax, [rcx + r11]
    and eax, NF - 1
    vmovss xmm0, [r8 + SV + rax * 4]
    vmovss xmm1, [r9 + r11 * 4]
    vandps xmm2, xmm1, xmm5
    vsubss xmm2, xmm4, xmm2
    vmulss xmm2, xmm2, xmm0
    vaddss xmm2, xmm2, xmm1
    vminss xmm2, xmm2, xmm4
    vmaxss xmm2, xmm2, xmm3
    vmovss [r9 + r11 * 4], xmm2
    inc r11d
    cmp r11d, GRAIN
    jb .smix
    inc dword [r8 + 0x38]
    mov dword [r8 + 0x40], 1
    jmp .go
.sempty:
    inc dword [r8 + 0x3C]
    jmp .go
.sbad:
    inc dword [r8 + 0x48]
    jmp .go

.hap:
    inc dword [r8 + 0x0C]
    mov [r8 + 0x20], rdi
    mov [r8 + 0x30], edx
    call .pcm
    test r9, r9
    jz .hbad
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
    xor r10d, r10d                 ; bit 0: the haptics on, bit 1: the speaker
    cmp dword [r8], MAGIC
    jne .h1
    or r10d, 1
.h1:
    cmp dword [r8 + 0x34], SMAGIC
    jne .h2
    or r10d, 2
.h2:
    test r10d, r10d
    jz .go
    call .queued
    jc .hempty
    test r10d, 1
    jz .hadv
    call .consts
    xor r11d, r11d
.mix:
    lea eax, [rcx + r11]
    and eax, NF - 1
    vmovss xmm0, [r8 + HV + rax * 4]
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
    inc dword [r8 + 0x10]
.hadv:
    add ecx, GRAIN
    mov [r8 + 8], ecx
    mov dword [r8 + 0x40], 0
    jmp .go
.hempty:
    inc dword [r8 + 0x14]
    mov dword [r8 + 0x40], 0       ; (the speaker had nothing either: nothing to move on)
    jmp .go
.hbad:
    inc dword [r8 + 0x18]
    jmp .go
