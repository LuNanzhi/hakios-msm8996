/*
 * Entry for fbdiag: a bare-metal probe of the msm8996 display path, booted by the phone's aboot
 * as a Linux arm64 Image (MMU and caches off, x0 = aboot's device tree). It paints the panel
 * through the framebuffer aboot left (MIPI_FB_ADDR) and then idles; a power cycle brings Android
 * back. Nothing is written to the storage.
 *
 * Load address: aboot ignores the boot image's addresses (ABOOT_IGNORE_BOOT_HEADER_ADDRS) and puts
 * the 64-bit kernel at 0x80080000 — the arm64 Image base 0x80000000 + the standard text_offset
 * 0x80000. The linker script links here.
 */
.global _start
.section .text.boot

_start:
    b       entry               /* code0 */
    .word   0                   /* code1 */
    .quad   0x80000             /* text_offset */
    .quad   0x00400000          /* image_size (4 MiB, generous) */
    .quad   0x0a                /* flags */
    .quad   0
    .quad   0
    .quad   0
    .ascii  "ARM\x64"
    .word   0

entry:
    msr     daifset, #0xf
    mov     x19, x0             /* keep the device tree */

    mrs     x1, CurrentEL
    lsr     x1, x1, #2
    adrp    x2, vectors
    add     x2, x2, :lo12:vectors
    cmp     x1, #2
    b.ne    1f
    msr     vbar_el2, x2
    b       2f
1:  msr     vbar_el1, x2
2:
    /* the stack: RAM below the framebuffer, above aboot's load area */
    ldr     x0, =0x83000000
    mov     sp, x0

    ldr     x0, =__bss_start
    ldr     x1, =__bss_end
3:  cmp     x0, x1
    b.ge    4f
    str     xzr, [x0], #8
    b       3b
4:
    mov     x0, x19
    bl      qcomloader_main
5:  wfe
    b       5b

/* Any exception: paint red and hold, so the failure is visible on the panel. */
.macro vec off
    .balign 0x80
    mov     x0, #\off
    b       fault_common
.endm

fault_common:
    mov     x19, x0
    ldr     x20, =0x83400000
    ldr     x21, =0xff0000ff         /* red, BGRA if the panel is little-endian RGBX */
    ldr     x22, =2073600            /* 1080 * 1920 */
1:  str     x21, [x20], #4
    subs    x22, x22, #1
    b.ne    1b
2:  wfe
    b       2b

    .balign 0x800
vectors:
    vec 0x000
    vec 0x080
    vec 0x100
    vec 0x180
    vec 0x200
    vec 0x280
    vec 0x300
    vec 0x380
    vec 0x400
    vec 0x480
    vec 0x500
    vec 0x580
    vec 0x600
    vec 0x680
    vec 0x700
    vec 0x780
