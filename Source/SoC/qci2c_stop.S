/* Replaces the clean-up function of qci2c8250 1.0.2100.0 at +0xA9E0 (x0 = session). Qualcomm's version looks for the DMA record at session+32 (it is at +24: null pointer, BSOD 0x7E when the driver is updated or the
   device is stopped) and frees the rings while the channels still run. Order as in Qualcomm's newer versions (1.0.4056 and later): stop, reset and release the channels, free the rings, unregister at qcgpi, free the record.
   Stack frame as before, so the unwind data stays valid. Build: see patch_qci2c.py */
        .set COMMAND, base + 0xABA0     /* (session, command, state to wait for, channel) -> 1 = done */
        .set FREE,    base + 0x8C78     /* (address, size, 4 = common buffer, device) */
        .set DATA_E,  0xE000
base:   .org 0xA9E0
        stp x19, x20, [sp, #-32]!
        str x21, [sp, #16]
        stp x29, x30, [sp, #-112]!
        mov x29, sp
        mov x19, x0
        ldr x20, [x19, #24]
        cbz x20, 9f
        adr x21, table
1:      ldrb w1, [x21], #1
        cbz w1, 2f
        ldrb w2, [x21], #1
        ldrb w3, [x21], #1
        mov x0, x19
        bl COMMAND
        tst w0, #0xff
        b.ne 1b
        b 9f                            /* channel did not stop: keep its memory */
2:      ldr x0, [x20, #48]
        mov w1, #256
        mov w2, #4
        ldr x3, [x19]
        bl FREE
        ldr x0, [x20, #72]
        mov w1, #256
        mov w2, #4
        ldr x3, [x19]
        bl FREE
        ldr x8, [x20]
        ldr x21, [x8, #40]              /* unregister */
        mov x15, x21
        adr x8, base + 0xE000
        ldr x8, [x8, #240]
        blr x8                          /* control flow check */
        ldr x0, [x20, #8]
        blr x21
        ldr x0, [x20, #120]
        cbz x0, 3f
        bl freepool
3:      mov x0, x20
        bl freepool
        str xzr, [x19, #24]
9:      mov w0, #0
        ldp x29, x30, [sp], #112
        ldr x21, [sp, #16]
        ldp x19, x20, [sp], #32
        ret
freepool: adr x8, base + 0xE000
        ldr x8, [x8, #168]
        mov w1, #26993
        movk w1, #12899, lsl #16
        br x8
table:  .byte 2,3,0, 2,3,1, 9,1,0, 9,1,1, 10,0,0, 10,0,1, 10,0,2, 0
        .balign 4
        .org 0xAB9C
        .org 0xE100
