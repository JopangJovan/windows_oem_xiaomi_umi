// CQCVideoEncoderMft::CopyInputFrame of qcvidencarm64xmf*8280.dll, rewritten for this chip's surfaces.
// Qualcomm's copies plain-memory pictures packed (rows = width). The locked input surface has rows of a multiple of
// 512 bytes and the colour plane directly after row <height>; releasing the lock moves it to the surface's own place
// (after a multiple of 32 rows), measured with a probe at 1280x720.
// (x0 this, x1 surface, w2 unused, x3 picture, w4 its row bytes, w5 width, w6 height) -> HRESULT. Leaf.
// The same code replaces the ARM64 copy and the ARM64EC copy (x64 programs), so it must not use x13, x14, x23,
// x24, x28 or v16-v31, which ARM64EC does not allow.
        .text
copy:   cbz x1, bad
        cbz x3, bad
        cbz w5, bad
        cbz w6, bad
        add w9, w5, #0x1ff
        and w9, w9, #0xfffffe00          // surface row bytes
        umull x10, w9, w6
        add x10, x1, x10                 // surface colour plane
        mov x11, x1                      // to
        mov x12, x3                      // from
        mov w8, w6                      // rows left
        mov w17, #0                      // 0 = brightness, 1 = colour
row:    mov x2, x11
        mov x15, x12
        mov w16, w5
        subs w16, w16, #16
        b.lo tail
chunk:  ldr q0, [x15], #16
        str q0, [x2], #16
        subs w16, w16, #16
        b.hs chunk
tail:   adds w16, w16, #16
        b.eq next
byte:   ldrb w7, [x15], #1
        strb w7, [x2], #1
        subs w16, w16, #1
        b.ne byte
next:   add x11, x11, w9, uxtw
        add x12, x12, w4, uxtw
        subs w8, w8, #1
        b.ne row
        cbnz w17, done
        mov w17, #1
        mov x11, x10                     // the source's colour rows follow its brightness rows directly
        lsr w8, w6, #1
        cbnz w8, row
done:   mov w0, #0
        ret
bad:    mov w0, #0x0057
        movk w0, #0x8007, lsl #16
        ret
