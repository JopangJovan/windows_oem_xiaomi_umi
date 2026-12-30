// The same copy as mftcopy.s for the x86 encoder plugins (qcvidencx86mf*8280.dll).
// thiscall: ecx = this; stack: surface, unused, picture, picture row bytes, width, height, unused. Returns HRESULT.
// Rows of the surface are a multiple of 512 bytes; the colour plane follows row <height> directly.
        .text
copy:   pushl %ebx
        pushl %esi
        pushl %edi
        pushl %ebp                      // arguments now start at 20(%esp)
        movl 20(%esp), %edi             // surface
        movl 28(%esp), %esi             // picture
        testl %edi, %edi
        jz bad
        testl %esi, %esi
        jz bad
        movl 36(%esp), %eax             // width
        testl %eax, %eax
        jz bad
        movl 40(%esp), %ebp             // height
        testl %ebp, %ebp
        jz bad
        leal 511(%eax), %ebx
        andl $0xfffffe00, %ebx          // surface row bytes
        movl %ebp, %edx
        shrl $1, %edx
        addl %edx, %ebp                 // brightness and colour rows
        movl 32(%esp), %edx             // picture row bytes
row:    pushl %edi
        pushl %esi
        movl %eax, %ecx
        shrl $2, %ecx
        rep movsl
        movl %eax, %ecx
        andl $3, %ecx
        rep movsb
        popl %esi
        popl %edi
        addl %ebx, %edi
        addl %edx, %esi
        decl %ebp
        jnz row
        xorl %eax, %eax
        jmp out
bad:    movl $0x80070057, %eax
out:    popl %ebp
        popl %edi
        popl %esi
        popl %ebx
        retl $28
