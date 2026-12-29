// Compiler helpers for the 32-bit test programs (they are built without the C runtime): divisions that the compiler does not do itself.
typedef unsigned int u32;
typedef unsigned long long u64;

static u64 div64(u64 n, u64 d, u64 *rest)
{
    u64 q = 0, r = 0;
    for (int i = 63; i >= 0; i--) {
        r = r << 1 | (n >> i & 1);
        if (r >= d) {
            r -= d;
            q |= 1ull << i;
        }
    }
    *rest = r;
    return q;
}

static long long sdiv64(long long n, long long d)
{
    u64 rest, q = div64(n < 0 ? -n : n, d < 0 ? -d : d, &rest);
    return (n < 0) != (d < 0) ? -(long long)q : (long long)q;
}

#ifdef __arm__
// Windows on 32-bit ARM: divisor first, then the number; quotient and rest are returned together
__asm__(".syntax unified\n.thumb\n"
        ".globl __rt_udiv\n.def __rt_udiv; .scl 2; .type 32; .endef\n.thumb_func\n__rt_udiv:\n"
        "mov r2, r0\nmov r3, r1\nudiv r0, r3, r2\nmls r1, r0, r2, r3\nbx lr\n"
        ".globl __rt_sdiv\n.def __rt_sdiv; .scl 2; .type 32; .endef\n.thumb_func\n__rt_sdiv:\n"
        "mov r2, r0\nmov r3, r1\nsdiv r0, r3, r2\nmls r1, r0, r2, r3\nbx lr\n");

u64 __rt_udiv64(u64 d, u64 n)
{
    u64 rest;
    return div64(n, d, &rest);
}

long long __rt_sdiv64(long long d, long long n)
{
    return sdiv64(n, d);
}
#else
u64 __stdcall udiv(u64 n, u64 d) __asm__("__aulldiv");
u64 __stdcall urem(u64 n, u64 d) __asm__("__aullrem");
long long __stdcall sdiv(long long n, long long d) __asm__("__alldiv");

u64 __stdcall udiv(u64 n, u64 d)
{
    u64 rest;
    return div64(n, d, &rest);
}

u64 __stdcall urem(u64 n, u64 d)
{
    u64 rest;
    div64(n, d, &rest);
    return rest;
}

long long __stdcall sdiv(long long n, long long d)
{
    return sdiv64(n, d);
}
#endif
