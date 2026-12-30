// The same copy as mftcopy.s for the ARM32 encoder plugins (qcvidencmf*8280.dll).
// r0 = this, r1 = surface, r2 unused, r3 = picture; stack: picture row bytes, width, height, unused. Returns HRESULT.
// Rows of the surface are a multiple of 512 bytes; the colour plane follows row <height> directly.
        .syntax unified
        .thumb
        .text
        .thumb_func
copy:   push {r4, r5, r6, r7, r8, lr}   // arguments now start at sp+24
        ldr r4, [sp, #24]               // picture row bytes
        ldr r5, [sp, #28]               // width
        ldr r6, [sp, #32]               // height
        cmp r1, #0
        beq bad
        cmp r3, #0
        beq bad
        cmp r5, #0
        beq bad
        cmp r6, #0
        beq bad
        add r2, r5, #496
        adds r2, #15
        bic r2, r2, #496                // surface row bytes: (width + 511) & ~511
        bic r2, r2, #15
        add r6, r6, r6, lsr #1          // brightness and colour rows
row:    mov r0, r1
        mov r12, r3
        subs r8, r5, #4
        blo tail
word:   ldr lr, [r12], #4
        str lr, [r0], #4
        subs r8, r8, #4
        bhs word
tail:   adds r8, r8, #4
        beq next
byte:   ldrb lr, [r12], #1
        strb lr, [r0], #1
        subs r8, r8, #1
        bne byte
next:   add r1, r2
        add r3, r4
        subs r6, #1
        bne row
        movs r0, #0
        pop {r4, r5, r6, r7, r8, pc}
bad:    movs r0, #0x57
        movt r0, #0x8007
        pop {r4, r5, r6, r7, r8, pc}
