/*
 * The vector (NEON) parts of the picture processing in isp.h. A file of its own: the compiler's arm_neon.h clashes with
 * the Windows headers.
 */
#include <arm_neon.h>
#include "pixels.h"

/* 16 values of 10 bits from 20 bytes of a raw line (the upper 8 bits of 4 pixels, then their low bits) */
void pixels_unpack(const unsigned char *line, unsigned short *to, unsigned width)
{
    static const uint8_t high[16] = {0, 1, 2, 3, 5, 6, 7, 8, 10, 11, 12, 13, 15, 16, 17, 18};
    static const uint8_t low[16] = {4, 4, 4, 4, 9, 9, 9, 9, 14, 14, 14, 14, 19, 19, 19, 19};
    static const int8_t shift[16] = {0, -2, -4, -6, 0, -2, -4, -6, 0, -2, -4, -6, 0, -2, -4, -6};
    uint8x16_t hi = vld1q_u8(high), lo = vld1q_u8(low), three = vdupq_n_u8(3);
    int8x16_t sh = vld1q_s8(shift);
    for (unsigned x = 0; x < width; x += 16, line += 20) {
        uint8x16x2_t in = {{vld1q_u8(line), vld1q_u8(line + 16)}};
        uint8x16_t upper = vqtbl2q_u8(in, hi), lower = vandq_u8(vshlq_u8(vqtbl2q_u8(in, lo), sh), three);
        vst1q_u16(to + x, vorrq_u16(vshll_n_u8(vget_low_u8(upper), 2), vmovl_u8(vget_low_u8(lower))));
        vst1q_u16(to + x + 8, vorrq_u16(vshll_n_u8(vget_high_u8(upper), 2), vmovl_u8(vget_high_u8(lower))));
    }
}

/* 2x2 color cells to one r, g, b each, black level taken off (stays negative where the noise goes below) */
void pixels_bin(const unsigned short *top, const unsigned short *bottom, short *r, short *g, short *b, unsigned width, unsigned red, int black_level)
{
    int16x8_t black = vdupq_n_s16((short)black_level);
    for (unsigned x = 0; x < width / 2; x += 8) {
        uint16x8x2_t t = vld2q_u16(top + 2 * x), u = vld2q_u16(bottom + 2 * x);
        uint16x8_t p[4] = {t.val[0], t.val[1], u.val[0], u.val[1]};
        /* red top left, top right, bottom left, bottom right: blue is opposite, green the other two */
        uint16x8_t green = vhaddq_u16(p[red ^ 1], p[red ^ 2]);
        vst1q_s16(r + x, vsubq_s16(vreinterpretq_s16_u16(p[red]), black));
        vst1q_s16(g + x, vsubq_s16(vreinterpretq_s16_u16(green), black));
        vst1q_s16(b + x, vsubq_s16(vreinterpretq_s16_u16(p[red ^ 3]), black));
    }
}

/* lens shading times white balance (16 pixels between two points of the shading grid), then the color matrix */
void pixels_shade_matrix(short *const in[3], unsigned short *const linear[3], unsigned width,
                         const int *const shade[3], const int k[3], const int m[9])
{
    static const int32_t count[4] = {0, 1, 2, 3};
    int32x4_t n = vld1q_s32(count), top = vdupq_n_s32(1023), zero = vdupq_n_s32(0);
    for (unsigned x = 0; x < width; x += 16) {
        int32x4_t gain[3], step[3];
        for (unsigned c = 0; c < 3; c++) {
            int delta = (shade[c][x / 16 + 1] - shade[c][x / 16]) * k[c] / 16; /* Q18 */
            gain[c] = vmlaq_n_s32(vdupq_n_s32(shade[c][x / 16] * k[c]), n, delta);
            step[c] = vdupq_n_s32(delta * 4);
        }
        for (unsigned i = 0; i < 16; i += 4) {
            int32x4_t v[3];
            for (unsigned c = 0; c < 3; c++) {
                int32x4_t value = vmovl_s16(vld1_s16(in[c] + x + i));
                v[c] = vminq_s32(vshrq_n_s32(vmulq_s32(value, vshrq_n_s32(gain[c], 8)), 10), top);
                gain[c] = vaddq_s32(gain[c], step[c]);
            }
            for (unsigned c = 0; c < 3; c++) {
                int32x4_t o = vmulq_n_s32(v[0], m[3 * c]);
                o = vmlaq_n_s32(o, v[1], m[3 * c + 1]);
                o = vmlaq_n_s32(o, v[2], m[3 * c + 2]);
                o = vminq_s32(vmaxq_s32(vshrq_n_s32(o, 10), zero), top);
                vst1_u16(linear[c] + x + i, vmovn_u32(vreinterpretq_u32_s32(o)));
            }
        }
    }
}

/* 128 + ((sum * saturation * scale / 128) >> 10), kept in video range */
static inline uint8x8_t chroma8(int16x8_t sum, unsigned saturation, int scale)
{
    int32x4_t lo = vmulq_n_s32(vmovl_s16(vget_low_s16(sum)), (int)saturation), hi = vmulq_n_s32(vmovl_high_s16(sum), (int)saturation);
    if (scale != 128) { /* divide as C does, toward zero */
        lo = vmulq_n_s32(lo, scale);
        hi = vmulq_n_s32(hi, scale);
        lo = vshrq_n_s32(vaddq_s32(lo, vreinterpretq_s32_u32(vshrq_n_u32(vreinterpretq_u32_s32(vshrq_n_s32(lo, 31)), 25))), 7);
        hi = vshrq_n_s32(vaddq_s32(hi, vreinterpretq_s32_u32(vshrq_n_u32(vreinterpretq_u32_s32(vshrq_n_s32(hi, 31)), 25))), 7);
    }
    int16x8_t v = vcombine_s16(vqmovn_s32(vshrq_n_s32(lo, 10)), vqmovn_s32(vshrq_n_s32(hi, 10)));
    v = vminq_s16(vmaxq_s16(vaddq_s16(v, vdupq_n_s16(128)), vdupq_n_s16(16)), vdupq_n_s16(240));
    return vmovn_u16(vreinterpretq_u16_s16(v));
}

/* NV12 line from r, g, b: BT.709, full range in, video range out; uv (or null): the color of two neighbors together */
void pixels_yuv(unsigned char *const rgb[3], unsigned char *line, unsigned char *uv, unsigned width, unsigned saturation)
{
    for (unsigned x = 0; x < width; x += 16) {
        uint8x16_t r = vld1q_u8(rgb[0] + x), g = vld1q_u8(rgb[1] + x), b = vld1q_u8(rgb[2] + x);
        uint16x8_t lo = vmlal_u8(vmlal_u8(vmull_u8(vget_low_u8(r), vdup_n_u8(54)), vget_low_u8(g), vdup_n_u8(183)), vget_low_u8(b), vdup_n_u8(19));
        uint16x8_t hi = vmlal_u8(vmlal_u8(vmull_u8(vget_high_u8(r), vdup_n_u8(54)), vget_high_u8(g), vdup_n_u8(183)), vget_high_u8(b), vdup_n_u8(19));
        uint8x16_t luma = vcombine_u8(vshrn_n_u16(lo, 8), vshrn_n_u16(hi, 8));
        uint8x8_t l = vshrn_n_u16(vmull_u8(vget_low_u8(luma), vdup_n_u8(220)), 8);
        uint8x8_t h = vshrn_n_u16(vmull_u8(vget_high_u8(luma), vdup_n_u8(220)), 8);
        vst1q_u8(line + x, vaddq_u8(vcombine_u8(l, h), vdupq_n_u8(16)));
        if (!uv)
            continue;
        /* sums of the two neighbors' red - Y and blue - Y */
        int16x8_t yy = vreinterpretq_s16_u16(vpaddlq_u8(luma));
        int16x8_t red = vsubq_s16(vreinterpretq_s16_u16(vpaddlq_u8(r)), yy);
        int16x8_t blue = vsubq_s16(vreinterpretq_s16_u16(vpaddlq_u8(b)), yy);
        uint8x8x2_t c;
        c.val[0] = chroma8(blue, saturation, 128);
        c.val[1] = chroma8(red, saturation, 150);
        vst2_u8(uv + x, c);
    }
}

static inline uint8x8_t blend8(uint8x8_t cur, uint8x8_t was, uint8x8_t limit, int16_t share)
{
    int16x8_t d = vreinterpretq_s16_u16(vsubl_u8(cur, was));
    uint16x8_t moved = vmovl_u8(vcge_u8(vabd_u8(cur, was), limit));
    int16x8_t k = vbslq_s16(vtstq_u16(moved, moved), vdupq_n_s16(256), vdupq_n_s16(share));
    int16x8_t step = vcombine_s16(vrshrn_n_s32(vmull_s16(vget_low_s16(d), vget_low_s16(k)), 8),
                                  vrshrn_n_s32(vmull_high_s16(d, k), 8));
    return vmovn_u16(vreinterpretq_u16_s16(vaddq_s16(vreinterpretq_s16_u16(vmovl_u8(was)), step)));
}

void pixels_blend(unsigned char *line, unsigned char *old, unsigned char *uv, unsigned char *old_uv, unsigned width,
                  int have_previous, int limit_value, int new_share, int motion_limit)
{
    uint8x8_t limit = vdup_n_u8((uint8_t)limit_value);
    for (unsigned x = 0; x < width; x += 8) {
        uint8x8_t cur = vld1_u8(line + x), was = vld1_u8(old + x);
        int sum = vaddlvq_s16(vreinterpretq_s16_u16(vsubl_u8(cur, was)));
        int motion = (sum < 0 ? -sum : sum) / 8;
        int share = !have_previous || motion >= motion_limit * 2 ? 256
                  : motion <= motion_limit ? new_share
                  : new_share + (256 - new_share) * (motion - motion_limit) / motion_limit;
        uint8x8_t mixed = blend8(cur, was, limit, (int16_t)share);
        vst1_u8(line + x, mixed);
        vst1_u8(old + x, mixed);
        if (uv) {
            mixed = blend8(vld1_u8(uv + x), vld1_u8(old_uv + x), limit, (int16_t)share);
            vst1_u8(uv + x, mixed);
            vst1_u8(old_uv + x, mixed);
        }
    }
}

/* Noise within a frame: each value becomes the mean of itself (counted twice) and those neighbors, three lines high and
 * 2 * reach + 1 values wide, that differ from it by no more than the threshold, so that edges stay. step: 1 for the
 * brightness plane, 2 for the interleaved color plane. */
void pixels_smooth(const unsigned char *up, const unsigned char *line, const unsigned char *down, unsigned char *to,
                   unsigned width, unsigned step, unsigned reach, int threshold)
{
    unsigned edge = step * reach, x;
    const unsigned char *rows[3] = {up, line, down};
    uint8x16_t t = vdupq_n_u8((uint8_t)threshold);
    for (x = 0; x < width && (threshold <= 0 || x < edge); x++)
        to[x] = line[x];
    for (; x + 16 + edge <= width; x += 16) {
        uint8x16_t mid = vld1q_u8(line + x), count = vdupq_n_u8(2);
        /* a single value brighter or darker than everything around it is a faulty or noisy pixel: pull it in first */
        uint8x16_t least = vdupq_n_u8(255), most = vdupq_n_u8(0);
        for (unsigned r = 0; r < 3; r++)
            for (int k = -1; k <= 1; k++) {
                if (r == 1 && !k)
                    continue;
                uint8x16_t n = vld1q_u8(rows[r] + x + k * (int)step);
                least = vminq_u8(least, n);
                most = vmaxq_u8(most, n);
            }
        mid = vminq_u8(vmaxq_u8(mid, least), most);
        uint16x8_t lo = vshll_n_u8(vget_low_u8(mid), 1), hi = vshll_high_n_u8(mid, 1);
        for (unsigned r = 0; r < 3; r++)
            for (int k = -(int)reach; k <= (int)reach; k++) {
                if (r == 1 && !k)
                    continue;
                uint8x16_t n = vld1q_u8(rows[r] + x + k * (int)step);
                uint8x16_t near_ = vcleq_u8(vabdq_u8(n, mid), t);
                uint8x16_t v = vandq_u8(n, near_);
                count = vsubq_u8(count, near_); /* all ones = -1 */
                lo = vaddw_u8(lo, vget_low_u8(v));
                hi = vaddw_high_u8(hi, v);
            }
        /* sum / count */
        uint16x8_t c_lo = vmovl_u8(vget_low_u8(count)), c_hi = vmovl_high_u8(count);
        float32x4_t q0 = vdivq_f32(vcvtq_f32_u32(vmovl_u16(vget_low_u16(lo))), vcvtq_f32_u32(vmovl_u16(vget_low_u16(c_lo))));
        float32x4_t q1 = vdivq_f32(vcvtq_f32_u32(vmovl_high_u16(lo)), vcvtq_f32_u32(vmovl_high_u16(c_lo)));
        float32x4_t q2 = vdivq_f32(vcvtq_f32_u32(vmovl_u16(vget_low_u16(hi))), vcvtq_f32_u32(vmovl_u16(vget_low_u16(c_hi))));
        float32x4_t q3 = vdivq_f32(vcvtq_f32_u32(vmovl_high_u16(hi)), vcvtq_f32_u32(vmovl_high_u16(c_hi)));
        uint16x8_t a = vcombine_u16(vmovn_u32(vcvtaq_u32_f32(q0)), vmovn_u32(vcvtaq_u32_f32(q1)));
        uint16x8_t b = vcombine_u16(vmovn_u32(vcvtaq_u32_f32(q2)), vmovn_u32(vcvtaq_u32_f32(q3)));
        vst1q_u8(to + x, vcombine_u8(vmovn_u16(a), vmovn_u16(b)));
    }
    for (; x < width; x++)
        to[x] = line[x];
}

/* a little more edge contrast: each value moves away from the mean around it; differences that are only grain stay */
void pixels_sharpen(const unsigned char *up, const unsigned char *line, const unsigned char *down, unsigned char *to,
                    unsigned width)
{
    to[0] = line[0];
    to[width - 1] = line[width - 1];
    for (unsigned x = 1; x + 1 < width; x++) {
        int around = (4 * line[x] + 2 * (line[x - 1] + line[x + 1] + up[x] + down[x]) + up[x - 1] + up[x + 1] + down[x - 1] +
                      down[x + 1]) >> 4;
        int d = line[x] - around;
        d = d > 2 ? d - 2 : d < -2 ? d + 2 : 0;
        int v = line[x] + d * 3 / 4;
        to[x] = (unsigned char)(v < 16 ? 16 : v > 235 ? 235 : v);
    }
}
