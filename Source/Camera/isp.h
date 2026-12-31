/*
 * Raw frames to NV12, automatic exposure, white balance and focus. Included by qccamavs8250.c. One output pixel per 2x2
 * color cell: black level, lens shading, white balance, color matrix for the light's color temperature, tone curve
 * (matrices, shading grids and curves: the phone's own tuning files, tuning.h), noise reduction over time. Six threads
 * share a frame. Exposure: always 30 frames per second; shutter in steps of 10 ms against 50 Hz flicker, then ISO
 * (sensor gain), then digital gain.
 */
#include "pixels.h"
#define WORKERS 6
#define CHUNK 16 /* lines a thread takes at a time: fast and slow cores each do what they can */
#define BLACK 64
#define MAX_W 1920
#define MAX_H 1080
#define MAX_RAW 4880 /* widest sensor line, rounded up */
#define LSC_N (MAX_W / 16 + 2) /* shading gain points, either way round */
#define FRAME_US 33333u
#define FLICKER_US 10000u /* light from 50 Hz mains */
#define GAIN_1X 256u
#define DIGITAL_MAX (8u * 256u)

struct statistics {
    LONG64 all[3], neutral[3]; /* signed: noise around black goes both ways */
    ULONG64 contrast, light;
    ULONG n_all, n_neutral, clipped, n_pixels;
};
struct band {
    struct isp *isp;
    PETHREAD thread;
    KEVENT go, done;
    struct statistics s;
    UCHAR rows[2][6096];
    /* one line at each stage */
    USHORT unpacked[2][MAX_RAW];
    SHORT bin[3][MAX_RAW / 2];
    SHORT in[3][MAX_W];
    int shade[3][MAX_W / 16 + 1];
    USHORT linear[3][MAX_W];
    UCHAR rgb[3][MAX_W];
};
struct isp {
    const struct sensor *sn;
    ULONG width, height;    /* of the frames handed out */
    ULONG turn;             /* degrees the picture is turned for the screen: 0 or 180 */
    ULONG crop_w, crop_h;   /* part of the binned sensor it shows */
    BOOLEAN flip;
    const UCHAR *raw;
    UCHAR *out;
    BOOLEAN quit, have_previous;
    volatile LONG next_line;
    ULONG saturation;       /* 1.0 = 256, less at high ISO */
    ULONG wb_r, wb_b;       /* white balance, 1.0 = 256 */
    ULONG digital;          /* 1.0 = 256 */
    int m[9];               /* color matrix, Q10 */
    ULONG nr_limit, nr_new, nr_motion; /* noise reduction, see pixels_blend() */
    ULONG64 total;          /* exposure: microseconds times sensor and digital gain (256 = 1x) */
    USHORT column[MAX_W];
    USHORT lsc[3][LSC_N][LSC_N]; /* Q10 gain every 16 output pixels */
    UCHAR previous[MAX_W * MAX_H * 3 / 2];
    struct band band[WORKERS];
};

static void invalidate(const UCHAR *p, SIZE_T len)
{
    for (SIZE_T i = 0; i < len + 63; i += 64)
        __asm__ volatile("dc civac, %0" :: "r"(p + i) : "memory");
}

/* The main sensor has half shaded focus pixels in fixed places (measured: a pair every 8 pixels on four of 8 lines),
   about half as bright. A copy of line y with them filled in from the same color two lines up and down. */
static const UCHAR *raw_line(const struct sensor *sn, const UCHAR *raw, ULONG y, ULONG stride, UCHAR *copy)
{
    static const signed char phase[8] = {0, -1, -1, 2, 6, -1, -1, 4};
    const UCHAR *line = raw + (SIZE_T)y * stride;
    int p = phase[y % 8];
    invalidate(line, stride);
    if (sn != &sensor_main || p < 0) {
        __dsb(_ARM64_BARRIER_SY);
        return line;
    }
    const UCHAR *up = y >= 2 ? line - 2 * stride : line + 2 * stride;
    const UCHAR *down = y + 2 < sn->height ? line + 2 * stride : line - 2 * stride;
    invalidate(up, stride);
    invalidate(down, stride);
    __dsb(_ARM64_BARRIER_SY);
    RtlCopyMemory(copy, line, stride);
    for (ULONG x = p; x + 1 < sn->width; x += 8) {
        ULONG o = x / 4 * 5 + x % 4; /* the upper 8 bits; the pair is in one 5 byte group */
        copy[o] = (UCHAR)((up[o] + down[o]) >> 1);
        copy[o + 1] = (UCHAR)((up[o + 1] + down[o + 1]) >> 1);
    }
    return copy;
}

/* one binned pixel (2x2 color cell, red at red_x, red_y): 10 bit values, the two greens averaged */
static __forceinline void cell(const UCHAR *top, const UCHAR *bottom, ULONG bx, ULONG red, int *r, int *g, int *b)
{
    ULONG group = (bx >> 1) * 5, i = (bx & 1) * 2;
    const UCHAR *t = top + group, *u = bottom + group;
    ULONG low_t = t[4], low_u = u[4];
    int p0 = (t[i] << 2) | ((low_t >> (2 * i)) & 3), p1 = (t[i + 1] << 2) | ((low_t >> (2 * i + 2)) & 3);
    int p2 = (u[i] << 2) | ((low_u >> (2 * i)) & 3), p3 = (u[i + 1] << 2) | ((low_u >> (2 * i + 2)) & 3);
    switch (red) { /* 0 top left, 1 top right, 2 bottom left, 3 bottom right */
    case 0: *r = p0; *g = (p1 + p2) >> 1; *b = p3; break;
    case 1: *r = p1; *g = (p0 + p3) >> 1; *b = p2; break;
    case 2: *r = p2; *g = (p0 + p3) >> 1; *b = p1; break;
    default: *r = p3; *g = (p1 + p2) >> 1; *b = p0; break;
    }
}

static __forceinline int clamp(int v, int low, int high) { return v < low ? low : v > high ? high : v; }

static void convert_lines(struct band *bd, ULONG first, ULONG last)
{
    struct isp *p = bd->isp;
    const struct sensor *sn = p->sn;
    const UCHAR *tone = sn->tuning->tone;
    ULONG w = p->width, h = p->height;
    ULONG bin_w = sn->width / 2, bin_h = sn->height / 2, stride = LINE_STRIDE(sn->width);
    ULONG crop_h = p->crop_h, red = sn->red_y * 2 + sn->red_x;
    /* sensor white (959 above black) becomes full scale */
    int k[3] = {(int)(p->wb_r * p->digital / 256 * 1023 / 959), (int)(p->digital * 1023 / 959),
                (int)(p->wb_b * p->digital / 256 * 1023 / 959)};
    /* at high ISO the matrix goes part of the way back to "no correction": it multiplies the noise */
    int m[9];
    for (ULONG i = 0; i < 9; i++) {
        int unit = i % 4 ? 0 : 1024;
        m[i] = unit + (((p->m[i] - unit) * (int)p->saturation) >> 8);
    }
    struct statistics s = bd->s;
    for (ULONG y = first; y < last; y++) {
        ULONG by = (bin_h - crop_h) / 2 + y * crop_h / h;
        if (p->flip)
            by = bin_h - 1 - by;
        const UCHAR *top = raw_line(sn, p->raw, by * 2, stride, bd->rows[0]);
        const UCHAR *bottom = raw_line(sn, p->raw, by * 2 + 1, stride, bd->rows[1]);
        UCHAR *line = p->out + (SIZE_T)y * w, *uv = p->out + (SIZE_T)w * h + (SIZE_T)(y / 2) * w;
        UCHAR *old = p->previous + (SIZE_T)y * w, *old_uv = p->previous + (SIZE_T)w * h + (SIZE_T)(y / 2) * w;
        ULONG gy = y / 16, fy = y % 16;
        BOOLEAN middle_line = y - h / 3 < h / 3, weighted_line = y - h / 4 < h / 2;
        pixels_unpack(top, bd->unpacked[0], sn->width);
        pixels_unpack(bottom, bd->unpacked[1], sn->width);
        pixels_bin(bd->unpacked[0], bd->unpacked[1], bd->bin[0], bd->bin[1], bd->bin[2], sn->width, red, BLACK);
        for (ULONG x = 0; x < w; x++) { /* the output's columns, scaled and turned */
            ULONG bx = p->column[x];
            bd->in[0][x] = bd->bin[0][bx];
            bd->in[1][x] = bd->bin[1][bx];
            bd->in[2][x] = bd->bin[2][bx];
        }
        /* lens shading on this line at every 16th pixel; statistics there */
        for (ULONG c = 0; c < 3; c++)
            for (ULONG gx = 0; gx <= w / 16; gx++)
                bd->shade[c][gx] = (p->lsc[c][gy][gx] * (16 - fy) + p->lsc[c][gy + 1][gx] * fy) >> 4;
        if (!(y & 15))
            for (ULONG x = 0; x < w; x += 16) {
                int sr = (bd->in[0][x] * bd->shade[0][x / 16]) >> 10, sg = (bd->in[1][x] * bd->shade[1][x / 16]) >> 10;
                int sb = (bd->in[2][x] * bd->shade[2][x / 16]) >> 10, g = bd->in[1][x];
                int weight = weighted_line && x - w / 4 < w / 2 ? 3 : 1; /* signed like the values */
                s.all[0] += sr * weight;
                s.all[1] += sg * weight;
                s.all[2] += sb * weight;
                s.n_all += weight;
                s.n_pixels++;
                s.clipped += g >= 1000 - BLACK;
                int rr = (int)(sr * p->wb_r >> 8), bb = (int)(sb * p->wb_b >> 8);
                if (sg > 16 && g < 900 && (rr > sg ? rr - sg : sg - rr) * 10 < sg * 3 && (bb > sg ? bb - sg : sg - bb) * 10 < sg * 3) {
                    s.neutral[0] += sr;
                    s.neutral[1] += sg;
                    s.neutral[2] += sb;
                    s.n_neutral++;
                }
            }
        /* lens shading, white balance, color matrix */
        short *in[3] = {bd->in[0], bd->in[1], bd->in[2]};
        unsigned short *linear[3] = {bd->linear[0], bd->linear[1], bd->linear[2]};
        const int *shade[3] = {bd->shade[0], bd->shade[1], bd->shade[2]};
        pixels_shade_matrix(in, linear, w, shade, k, m);
        for (ULONG x = 0; x < w; x++) { /* the tone curve */
            bd->rgb[0][x] = tone[bd->linear[0][x]];
            bd->rgb[1][x] = tone[bd->linear[1][x]];
            bd->rgb[2][x] = tone[bd->linear[2][x]];
        }
        if (middle_line && !(y & 1)) { /* focus: blocks of 4 pixels, against noise */
            int before = -1;
            for (ULONG x = (w / 3 + 3) & ~3u; x < w / 3 + w / 3 + 4 && x + 4 <= w; x += 4) {
                int block = 0, inside = 0;
                for (ULONG i = x; i < x + 4; i++)
                    if (i - w / 3 < w / 3) {
                        block += bd->rgb[1][i];
                        inside++;
                    }
                if (inside < 4)
                    break;
                if (before >= 0) {
                    int diff = block > before ? block - before : before - block;
                    if (diff > 12 + (int)p->nr_limit) /* more than grain */
                        s.contrast += (ULONG64)diff * diff;
                }
                s.light += block;
                before = block;
            }
        }
        UCHAR *rgb[3] = {bd->rgb[0], bd->rgb[1], bd->rgb[2]};
        pixels_yuv(rgb, line, y & 1 ? NULL : uv, w, p->saturation);
        /* noise reduction over time, without trails: see pixels_blend() */
        pixels_blend(line, old, y & 1 ? NULL : uv, old_uv, w, p->have_previous, p->nr_limit, p->nr_new, p->nr_motion);
    }
    bd->s = s;
}

static void take_lines(struct band *bd)
{
    struct isp *p = bd->isp;
    for (;;) {
        ULONG first = (ULONG)(InterlockedExchangeAdd(&p->next_line, CHUNK));
        if (first >= p->height)
            break;
        convert_lines(bd, first, min(first + CHUNK, p->height));
    }
}

static void band_thread(PVOID context)
{
    struct band *bd = context;
    KeSetPriorityThread(KeGetCurrentThread(), 10);
    for (;;) {
        KeWaitForSingleObject(&bd->go, Executive, KernelMode, FALSE, NULL);
        if (bd->isp->quit)
            break;
        take_lines(bd);
        KeSetEvent(&bd->done, 0, FALSE);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static void convert(struct isp *p, const UCHAR *raw, UCHAR *out)
{
    p->raw = raw;
    p->out = out;
    p->next_line = 0;
    ULONG running = 0;
    for (ULONG i = 0; i < WORKERS; i++)
        if (p->band[i].thread) {
            running++;
            KeSetEvent(&p->band[i].go, 0, FALSE);
        }
    if (!running)
        take_lines(&p->band[0]); /* no threads: do it here */
    for (ULONG i = 0; i < WORKERS; i++)
        if (p->band[i].thread)
            KeWaitForSingleObject(&p->band[i].done, Executive, KernelMode, FALSE, NULL);
    p->have_previous = TRUE;
}

static BOOLEAN registry_dword(HANDLE root, PCWSTR path, PCWSTR value_name, ULONG *result, LONGLONG *written)
{
    UNICODE_STRING name, value;
    OBJECT_ATTRIBUTES oa;
    HANDLE key;
    UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    KEY_VALUE_PARTIAL_INFORMATION *v = (KEY_VALUE_PARTIAL_INFORMATION *)buffer;
    ULONG length;
    BOOLEAN found = FALSE;
    RtlInitUnicodeString(&name, path);
    RtlInitUnicodeString(&value, value_name);
    InitializeObjectAttributes(&oa, &name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, root, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &oa)))
        return FALSE;
    if (NT_SUCCESS(ZwQueryValueKey(key, &value, KeyValuePartialInformation, buffer, sizeof(buffer), &length)) && v->Type == REG_DWORD) {
        *result = *(ULONG *)v->Data;
        found = TRUE;
    }
    if (found) {
        UCHAR info[sizeof(KEY_BASIC_INFORMATION) + 64];
        NTSTATUS status = ZwQueryKey(key, KeyBasicInformation, info, sizeof(info), &length);
        *written = NT_SUCCESS(status) || status == STATUS_BUFFER_OVERFLOW ? ((KEY_BASIC_INFORMATION *)info)->LastWriteTime.QuadPart : 0;
    }
    ZwClose(key);
    return found;
}

/* The screen's orientation: 0 portrait, 1 to 3 turned by 90 to 270 degrees. From the display configuration Windows
   saved last (Rotation 1 to 4), which follows the tilt sensor and the Settings page. AutoRotation\LastOrientation
   does not: it was seen to say landscape with the screen in portrait. */
static ULONG screen_orientation(void)
{
    UNICODE_STRING root_name = RTL_CONSTANT_STRING(
        L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers\\Configuration");
    OBJECT_ATTRIBUTES oa;
    HANDLE root;
    ULONG orientation = 1, length;
    LONGLONG newest = -1;
    union {
        KEY_BASIC_INFORMATION info;
        UCHAR bytes[sizeof(KEY_BASIC_INFORMATION) + 256 * sizeof(WCHAR)];
    } key;
    WCHAR path[256 + 8];
    InitializeObjectAttributes(&oa, &root_name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&root, KEY_ENUMERATE_SUB_KEYS, &oa)))
        return orientation;
    for (ULONG i = 0; NT_SUCCESS(ZwEnumerateKey(root, i, KeyBasicInformation, &key, sizeof(key), &length)); i++) {
        ULONG n = key.info.NameLength / sizeof(WCHAR), rotation;
        LONGLONG written;
        if (n > 256)
            continue;
        RtlCopyMemory(path, key.info.Name, n * sizeof(WCHAR));
        RtlCopyMemory(path + n, L"\\00\\00", 7 * sizeof(WCHAR));
        if (registry_dword(root, path, L"Rotation", &rotation, &written) && rotation >= 1 && rotation <= 4 && written > newest) {
            newest = written;
            orientation = rotation - 1;
        }
    }
    ZwClose(root);
    return orientation;
}

/* Whether to turn the picture (degrees) for the screen as it is now; the sensors' pictures are upright with the phone's
   right edge down (orientation 1). Seen with the Camera app: in landscape it shows the frames as they come; in portrait
   it turns them 90 degrees clockwise itself. So: rear camera 180 except in orientation 1, front camera 180 only in
   orientation 3. */
static ULONG screen_turn(const struct sensor *sn)
{
    static const ULONG rear[4] = {180, 0, 180, 180}, front[4] = {0, 0, 0, 180};
    ULONG orientation = screen_orientation();
    return sn == &sensor_front ? front[orientation] : rear[orientation];
}

/* which sensor pixels make the picture, for a turn; between frames only */
static void isp_turn(struct isp *p, ULONG turn)
{
    if (turn == p->turn)
        return;
    const struct sensor *sn = p->sn;
    ULONG bin_w = sn->width / 2, bin_h = sn->height / 2, w = p->width, h = p->height;
    p->crop_w = bin_w >= 1920 && sn != &sensor_main ? 1920 : bin_w;
    p->crop_h = p->crop_w * 9 / 16;
    p->turn = turn;
    p->flip = sn->turned != (turn == 180);
    p->have_previous = FALSE;
    ULONG crop_w = p->crop_w, crop_h = p->crop_h;
    for (ULONG x = 0; x < w; x++) {
        ULONG bx = (bin_w - crop_w) / 2 + x * crop_w / w;
        p->column[x] = (USHORT)(p->flip ? bin_w - 1 - bx : bx);
    }
    /* lens shading: the grid covers the whole sensor; find where each output point lies on it (in 1/65536 of it) */
    for (ULONG j = 0; j < h / 16 + 2; j++) {
        ULONG by = (bin_h - crop_h) / 2 + min(j * 16, h - 1) * crop_h / h;
        if (p->flip)
            by = bin_h - 1 - by;
        ULONG v = (ULONG)((sn->field_y0 + (ULONG64)(2 * by + 1) * (sn->field_y1 - sn->field_y0) / sn->height) * 65536 / 1000);
        for (ULONG i = 0; i < w / 16 + 1; i++) {
            ULONG bx = (bin_w - crop_w) / 2 + min(i * 16, w - 1) * crop_w / w;
            if (p->flip)
                bx = bin_w - 1 - bx;
            ULONG u = (ULONG)((sn->field_x0 + (ULONG64)(2 * bx + 1) * (sn->field_x1 - sn->field_x0) / sn->width) * 65536 / 1000);
            ULONG gx = min(u * 16 >> 16, 15), gy = min(v * 12 >> 16, 11);
            ULONG fx = u * 16 - (gx << 16), fy = v * 12 - (gy << 16);
            for (ULONG c = 0; c < 3; c++) {
                const USHORT(*t)[17] = sn->tuning->lsc[c];
                ULONG a = (ULONG)(((ULONG64)t[gy][gx] * (65536 - fx) + (ULONG64)t[gy][gx + 1] * fx) >> 16);
                ULONG b = (ULONG)(((ULONG64)t[gy + 1][gx] * (65536 - fx) + (ULONG64)t[gy + 1][gx + 1] * fx) >> 16);
                p->lsc[c][j][i] = (USHORT)(((ULONG64)a * (65536 - fy) + (ULONG64)b * fy) >> 16);
            }
        }
    }
}

static void isp_end(struct isp *p)
{
    p->quit = TRUE;
    for (ULONG i = 0; i < WORKERS; i++) {
        if (!p->band[i].thread)
            continue;
        KeSetEvent(&p->band[i].go, 0, FALSE);
        KeWaitForSingleObject(p->band[i].thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(p->band[i].thread);
        p->band[i].thread = NULL;
    }
}

/* color temperature from the white balance (warm light needs little red and much blue gain), and its matrix */
static ULONG color_matrix(struct isp *p)
{
    static const ULONG q[] = {550, 850, 1150, 1400}, t[] = {2800, 4000, 5000, 6500};
    ULONG ratio = p->wb_r * 1000 / p->wb_b, kelvin = t[0];
    if (ratio >= q[3])
        kelvin = t[3];
    else
        for (ULONG i = 0; i < 3; i++)
            if (ratio >= q[i] && ratio < q[i + 1])
                kelvin = t[i] + (ratio - q[i]) * (t[i + 1] - t[i]) / (q[i + 1] - q[i]);
    const struct tuning *tn = p->sn->tuning;
    const struct ccm *low = &tn->ccm[0], *high = &tn->ccm[0];
    for (ULONG i = 0; i < tn->n_ccm; i++) {
        high = &tn->ccm[i];
        if (high->kelvin >= kelvin)
            break;
        low = high;
    }
    int span = high->kelvin - low->kelvin, part = (int)kelvin - low->kelvin;
    part = span <= 0 ? 0 : clamp(part, 0, span);
    for (ULONG i = 0; i < 9; i++)
        p->m[i] = low->m[i] + (span > 0 ? (high->m[i] - low->m[i]) * part / span : 0);
    return kelvin;
}

/* splits the wanted exposure into shutter lines, sensor gain and digital gain */
static void exposure_split(struct isp *p, ULONG *lines, ULONG *gain)
{
    const struct sensor *sn = p->sn;
    ULONG64 us = p->total / GAIN_1X;
    if (us >= FLICKER_US) {
        us = us / FLICKER_US * FLICKER_US; /* whole flicker periods, the longest that fit a frame: lowest ISO */
        if (us > 3 * FLICKER_US)
            us = 3 * FLICKER_US;
    }
    if (us < 60)
        us = 60;
    ULONG64 g = p->total / us;
    g = g < GAIN_1X ? GAIN_1X : g;
    ULONG64 digital = 256;
    if (g > sn->max_gain) {
        digital = g * 256 / sn->max_gain;
        g = sn->max_gain;
    }
    p->digital = (ULONG)(digital > DIGITAL_MAX ? DIGITAL_MAX : digital);
    ULONG l = (ULONG)(us * sn->frame_lines / FRAME_US);
    *lines = l < 4 ? 4 : l > sn->frame_lines - 8 ? sn->frame_lines - 8 : l;
    *gain = (ULONG)g;
    /* more noise reduction at high ISO */
    ULONG all = (ULONG)(g * p->digital / 256) / GAIN_1X;
    p->nr_limit = all <= 2 ? 6 : all <= 8 ? 10 : all <= 32 ? 18 : 26;
    p->nr_new = all <= 2 ? 192 : all <= 8 ? 144 : all <= 32 ? 112 : 96;
    p->nr_motion = all <= 2 ? 2 : all <= 8 ? 2 : all <= 32 ? 3 : 4;
    p->saturation = all <= 4 ? 272 : all >= 64 ? 128 : 272 - (all - 4) * (272 - 128) / 60;
}

static void isp_start(struct isp *p, const struct sensor *sn, ULONG w, ULONG h)
{
    p->sn = sn;
    p->width = w;
    p->height = h;
    p->quit = p->have_previous = FALSE;
    p->wb_r = 500;
    p->wb_b = 440;
    p->total = 30000ull * 4 * GAIN_1X;
    p->saturation = 256;
    color_matrix(p);
    p->turn = ~0u;
    isp_turn(p, screen_turn(sn));
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    for (ULONG i = 0; i < WORKERS; i++) {
        struct band *bd = &p->band[i];
        HANDLE t;
        bd->isp = p;
        bd->thread = NULL;
        RtlZeroMemory(&bd->s, sizeof(bd->s));
        KeInitializeEvent(&bd->go, SynchronizationEvent, FALSE);
        KeInitializeEvent(&bd->done, SynchronizationEvent, FALSE);
        if (!NT_SUCCESS(PsCreateSystemThread(&t, THREAD_ALL_ACCESS, &oa, NULL, NULL, band_thread, bd)))
            continue;
        ObReferenceObjectByHandle(t, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&bd->thread, NULL);
        ZwClose(t);
    }
}
