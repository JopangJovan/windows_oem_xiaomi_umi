/* Speaker tuning: more bass and an even loudness, as Android's music path has it on this phone.
 *
 * Three bands (up to 400 Hz, up to 5 kHz, above). Each band has a gain for quiet sound and a level it is not raised above;
 * a limiter with 1 ms of look-ahead keeps the sum from clipping. The numbers come from measurements with the phone's own
 * microphone (test tones at -26 and -14 dB, Android's music path against the untuned path). The bass level stays at the
 * one Android gives to the same amplifiers. Whole numbers only: 16-bit samples are kept with 11 more bits.
 */
#include "umi_hw.h"
#include "umi_tune.h"

#define BLOCK   48u /* 1 ms */
#define FRAC    11
#define GAIN1   4096     /* gain 1.0 */
#define TOP     29200    /* limiter: -1 dB */

enum { B_HP100A, B_HP100B, B_LP400, B_HP400, B_LP5K, B_HP5K };
static const s32 k_coef[][5] = {
    {265216637, -530433274, 265216637, -530410551, 262020541}, /* B_HP100A */
    {267086077, -534172155, 267086077, -534149272, 265759582}, /* B_HP100B */
    {177377, 354753, 177377, -517002385, 249276435}, /* B_LP400 */
    {258678569, -517357138, 258678569, -517002385, 249276435}, /* B_HP400 */
    {19389328, 38778656, 19389328, -297756337, 106878193}, /* B_LP5K */
    {168267496, -336534993, 168267496, -297756337, 106878193}, /* B_HP5K */
};

static const struct {
    s32 gain;  /* for quiet sound */
    u32 level; /* mean level (16-bit units) the band is not raised above */
} k_band[3] = {
    {28997 /* +17 dB */, 8231 /* -12 dB */},
    {6492 /* +4 dB */, 3277 /* -20 dB */},
    {14533 /* +11 dB */, 4125 /* -18 dB */},
};

typedef struct {
    s32 x1, x2, y1, y2;
} CELL;

static struct {
    CELL c[2][10];
    s32 late[2][BLOCK]; /* the block that waits for the limiter */
    u64 mean[3];        /* mean square of each band */
    s32 gain[3];
    s32 need, lim; /* limiter: what the waiting block needs, what is applied now */
} g_t;

static s32 cell(CELL *c, const s32 *k, s32 x)
{
    s64 a = (s64)k[0] * x + (s64)k[1] * c->x1 + (s64)k[2] * c->x2 - (s64)k[3] * c->y1 - (s64)k[4] * c->y2;
    s32 y = (s32)((a + (1 << 27)) >> 28);
    c->x2 = c->x1;
    c->x1 = x;
    c->y2 = c->y1;
    c->y1 = y;
    return y;
}

static u32 root(u64 v)
{
    u64 r = 0, b = 1ull << 46;
    while (b > v)
        b >>= 2;
    for (; b; b >>= 2) {
        if (v >= r + b) {
            v -= r + b;
            r = (r >> 1) + b;
        } else
            r >>= 1;
    }
    return (u32)r;
}

void umi_tune_reset(void)
{
    RtlZeroMemory(&g_t, sizeof(g_t));
    for (u32 b = 0; b < 3; b++)
        g_t.gain[b] = k_band[b].gain;
    g_t.need = g_t.lim = GAIN1;
}

static void block(s16 *pcm)
{
    s32 band[3][2][BLOCK], next[3], peak = 0;
    for (u32 ch = 0; ch < 2; ch++) {
        CELL *c = g_t.c[ch];
        for (u32 i = 0; i < BLOCK; i++) {
            s32 x = (s32)pcm[2 * i + ch] * (1 << FRAC);
            x = cell(&c[1], k_coef[B_HP100B], cell(&c[0], k_coef[B_HP100A], x));
            s32 up = cell(&c[5], k_coef[B_HP400], cell(&c[4], k_coef[B_HP400], x));
            band[0][ch][i] = cell(&c[3], k_coef[B_LP400], cell(&c[2], k_coef[B_LP400], x));
            band[1][ch][i] = cell(&c[7], k_coef[B_LP5K], cell(&c[6], k_coef[B_LP5K], up));
            band[2][ch][i] = cell(&c[9], k_coef[B_HP5K], cell(&c[8], k_coef[B_HP5K], up));
        }
    }
    for (u32 b = 0; b < 3; b++) {
        u64 sum = 0;
        for (u32 ch = 0; ch < 2; ch++)
            for (u32 i = 0; i < BLOCK; i++) {
                s64 v = band[b][ch][i] >> 4; /* 7 bits below the 16-bit unit */
                sum += (u64)(v * v);
            }
        sum /= 2u * BLOCK;
        /* rises in about 15 ms, falls in about 250 ms */
        if (sum > g_t.mean[b])
            g_t.mean[b] += (sum - g_t.mean[b]) >> 4;
        else
            g_t.mean[b] -= (g_t.mean[b] - sum) >> 8;
        u64 rms = root(g_t.mean[b]);
        u64 most = rms ? ((u64)k_band[b].level * GAIN1 << 7) / rms : ~0ull;
        next[b] = most < (u64)k_band[b].gain ? (s32)most : k_band[b].gain;
    }

    s32 sum[2][BLOCK];
    for (u32 ch = 0; ch < 2; ch++)
        for (u32 i = 0; i < BLOCK; i++) {
            s64 v = 0;
            for (u32 b = 0; b < 3; b++)
                v += (s64)band[b][ch][i] * (g_t.gain[b] + (next[b] - g_t.gain[b]) * (s32)(i + 1) / (s32)BLOCK);
            s32 y = (s32)(v >> (12 + FRAC - 4)); /* 4 bits below the 16-bit unit */
            sum[ch][i] = y;
            if (y < 0)
                y = -y;
            if (y > peak)
                peak = y;
        }
    for (u32 b = 0; b < 3; b++)
        g_t.gain[b] = next[b];

    s32 need = peak > TOP * 16 ? (s32)((s64)TOP * 16 * GAIN1 / peak) : GAIN1;
    s32 end = g_t.lim + ((GAIN1 - g_t.lim) >> 6) + (g_t.lim < GAIN1); /* back up in about 60 ms */
    if (end > g_t.need)
        end = g_t.need;
    if (end > need)
        end = need;
    for (u32 ch = 0; ch < 2; ch++)
        for (u32 i = 0; i < BLOCK; i++) {
            s32 g = g_t.lim + (end - g_t.lim) * (s32)(i + 1) / (s32)BLOCK;
            s32 y = (s32)(((s64)g_t.late[ch][i] * g + (1 << 15)) >> 16);
            pcm[2 * i + ch] = (s16)(y > 32767 ? 32767 : (y < -32768 ? -32768 : y));
            g_t.late[ch][i] = sum[ch][i];
        }
    g_t.lim = end;
    g_t.need = need;
}

/* 16-bit stereo at 48 kHz, whole milliseconds; the sound comes out 1 ms later */
void umi_tune(s16 *pcm, u32 frames)
{
    for (; frames >= BLOCK; frames -= BLOCK, pcm += 2 * BLOCK)
        block(pcm);
}
