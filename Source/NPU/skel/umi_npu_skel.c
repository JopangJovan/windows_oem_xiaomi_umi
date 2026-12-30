/* libumi_npu_skel.so: small compute program for the Hexagon 698 (v66, HVX 128 byte) in the Mi 10. Own code, unsigned
 * process. */
#include <hexagon_types.h>
#include <hvx_hexagon_protos.h>
typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;

typedef struct {
    void *pv;
    u32 len;
} remote_arg;

extern int qurt_hvx_lock(int), qurt_hvx_unlock(void), qurt_hvx_get_units(void), HAP_power_set(void *, void *);
extern u64 HAP_perf_get_time_us(void), HAP_perf_get_pcycles(void);

/* byte layout as in Qualcomm's libbenchmark_skel.so (enums are one byte) */
static int power(u32 corner)
{
    u32 b[30];
    u8 *r = (u8 *)b;
    int e1, e2, e3;
    u32 i;
    for (i = 0; i < 30; i++)
        ((volatile u32 *)b)[i] = 0;
    r[0] = 3;
    r[8] = 4;
    e1 = HAP_power_set(0, b); /* application type: compute */
    for (i = 0; i < 30; i++)
        ((volatile u32 *)b)[i] = 0;
    r[0] = 7;
    r[8] = 1;
    r[9] = 4;
    r[10] = 1;
    b[3] = 100;
    r[16] = 1;
    r[20] = (u8)corner;
    e2 = HAP_power_set(0, b); /* clock */
    for (i = 0; i < 30; i++)
        ((volatile u32 *)b)[i] = 0;
    r[0] = 2;
    r[8] = 1;
    e3 = HAP_power_set(0, b); /* vector unit on */
    return (e1 != 0) | (e2 != 0) << 1 | (e3 != 0) << 2;
}

static int power_off(void)
{
    u32 b[30], i;
    for (i = 0; i < 30; i++)
        ((volatile u32 *)b)[i] = 0;
    ((u8 *)b)[0] = 2;
    return HAP_power_set(0, b);
}

/* C[m][128] = A[m][k] * B[k][128]; B is packed: 4 rows interleaved, so one 32-bit lane holds 4 neighbours of a column
 */
static void matmul(const u8 *a, const u8 *b, u32 *c, u32 m, u32 k)
{
    const HVX_Vector *vb = (const HVX_Vector *)b;
    HVX_Vector *vc = (HVX_Vector *)c;
    for (u32 i = 0; i < m; i++) {
        const int *pa = (const int *)(a + i * k);
        const HVX_Vector *p = vb;
        HVX_Vector s0 = Q6_V_vzero(), s1 = s0, s2 = s0, s3 = s0;
        for (u32 j = 0; j < k / 4; j++) {
            HVX_Vector x = Q6_V_vsplat_R(*pa++);
            s0 = Q6_Vuw_vrmpyacc_VuwVubVub(s0, *p++, x);
            s1 = Q6_Vuw_vrmpyacc_VuwVubVub(s1, *p++, x);
            s2 = Q6_Vuw_vrmpyacc_VuwVubVub(s2, *p++, x);
            s3 = Q6_Vuw_vrmpyacc_VuwVubVub(s3, *p++, x);
        }
        *vc++ = s0;
        *vc++ = s1;
        *vc++ = s2;
        *vc++ = s3;
    }
}

__attribute__((visibility("default"))) int umi_npu_skel_invoke(u32 sc, remote_arg *p)
{
    u32 mid = (sc >> 24) & 31, *in, *out;
    switch (mid) {
    case 0: /* {clock level} -> {power result, HVX units} */
        if (p[0].len < 4 || p[1].len < 8)
            return 14;
        in = p[0].pv;
        out = p[1].pv;
        out[0] = (u32)power(in[0]);
        out[1] = (u32)qurt_hvx_get_units();
        return 0;
    case 1: /* {m, k, repeats}, A, B -> {us, cycles lo, cycles hi, lock result}, C */
    {
        u64 t, y;
        int l;
        in = p[0].pv;
        out = p[3].pv;
        if (p[0].len < 12 || p[3].len < 16 || !in[0] || !in[1] || in[0] > 4096 || in[1] > 8192 || in[2] > 100000 || (in[1] & 3) || p[1].len < in[0] * in[1] || p[2].len < in[1] * 128 ||
            p[4].len < in[0] * 512)
            return 14;
        if (((u32)p[2].pv | (u32)p[4].pv) & 127)
            return 15;
        l = qurt_hvx_lock(1);
        if (l) {
            out[3] = (u32)l;
            return 16;
        }
        t = HAP_perf_get_time_us();
        y = HAP_perf_get_pcycles();
        for (u32 r = 0; r < in[2]; r++) {
            matmul(p[1].pv, p[2].pv, p[4].pv, in[0], in[1]);
            __asm__ volatile("" ::: "memory");
        }
        y = HAP_perf_get_pcycles() - y;
        t = HAP_perf_get_time_us() - t;
        qurt_hvx_unlock();
        out[0] = (u32)t;
        out[1] = (u32)y;
        out[2] = (u32)(y >> 32);
        out[3] = 0;
        return 0;
    }
    case 2: return power_off();
    }
    return 20;
}
