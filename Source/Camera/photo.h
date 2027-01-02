/*
 * Still photos at the sensor's full resolution (the video path takes one pixel per 2x2 color cell). Every sensor pixel
 * gets all three colors from its neighbors (Malvar, He and Cutler, 5x5), with the same black level, shading, white
 * balance, color matrix and tone curve as video. Then noise reduction in dim light or a little sharpening in good
 * light. Included by qccamavs8250.c after isp.h; runs on the same threads.
 */
#define PHOTO_STEP 64 /* sensor pixels between two points of the shading gain */

/* lens shading at a sensor pixel, Q10 */
static int shading_at(const struct sensor *sn, ULONG c, ULONG x, ULONG y)
{
    ULONG u = (ULONG)((sn->field_x0 + (ULONG64)x * (sn->field_x1 - sn->field_x0) / sn->width) * 65536 / 1000);
    ULONG v = (ULONG)((sn->field_y0 + (ULONG64)y * (sn->field_y1 - sn->field_y0) / sn->height) * 65536 / 1000);
    ULONG gx = min(u * 16 >> 16, 15), gy = min(v * 12 >> 16, 11);
    ULONG fx = u * 16 - (gx << 16), fy = v * 12 - (gy << 16);
    const USHORT(*t)[17] = sn->tuning->lsc[c];
    ULONG a = (ULONG)(((ULONG64)t[gy][gx] * (65536 - fx) + (ULONG64)t[gy][gx + 1] * fx) >> 16);
    ULONG b = (ULONG)(((ULONG64)t[gy + 1][gx] * (65536 - fx) + (ULONG64)t[gy + 1][gx + 1] * fx) >> 16);
    return (int)(((ULONG64)a * (65536 - fy) + (ULONG64)b * fy) >> 16);
}

/* --- dim light: several frames into one. Each frame is moved by the shake found from the sums of its columns and rows
 * (even steps, which keeps the color pattern); a pixel counts only if it is near the mean so far, so that moving things
 * do not smear. --- */
#define MERGE_FRAMES 8u
#define SHIFT_MOST 64 /* in steps of two pixels */

/* sums of a frame's columns (every second pixel) and rows (every second line), of the same color each time */
static void projections(struct isp *p, const UCHAR *raw, int *col, int *row)
{
    const struct sensor *sn = p->sn;
    ULONG stride = LINE_STRIDE(sn->width);
    RtlZeroMemory(col, sizeof(int) * (sn->width / 2));
    for (ULONG y = 0; y < sn->height; y += 2) {
        const UCHAR *line = raw_line(sn, raw, y, stride, p->band[0].rows[0]);
        int sum = 0;
        for (ULONG x = 0; x < sn->width; x += 32)
            sum += line[x / 4 * 5];
        row[y / 2] = sum;
        if (!(y & 31))
            for (ULONG x = 0; x < sn->width; x += 2)
                col[x / 2] += line[x / 4 * 5 + x % 4];
    }
}

/* how far (in steps) b is moved against a */
static int best_shift(const int *a, const int *b, int n)
{
    int best = 0;
    LONG64 least = -1;
    for (int d = -SHIFT_MOST; d <= SHIFT_MOST; d++) {
        LONG64 off = 0, sad = 0;
        int count = n - 2 * SHIFT_MOST;
        for (int i = SHIFT_MOST; i < n - SHIFT_MOST; i++)
            off += b[i + d] - a[i];
        off /= count; /* a change of brightness is not a movement */
        for (int i = SHIFT_MOST; i < n - SHIFT_MOST; i++) {
            LONG64 v = b[i + d] - a[i] - off;
            sad += v < 0 ? -v : v;
        }
        if (least < 0 || sad < least || (sad == least && (d < 0 ? -d : d) < (best < 0 ? -best : best))) {
            least = sad;
            best = d;
        }
    }
    return best;
}

static void merge_lines(struct band *bd, ULONG first, ULONG last)
{
    struct isp *p = bd->isp;
    const struct sensor *sn = p->sn;
    int w = (int)sn->width, h = (int)sn->height, dx = p->shift_x, dy = p->shift_y;
    for (ULONG y = first; y < last; y++) {
        int from_y = (int)y + dy;
        if (from_y < 0 || from_y >= h)
            continue;
        pixels_unpack(raw_line(sn, p->raw, from_y, LINE_STRIDE(sn->width), bd->rows[0]), bd->unpacked[0], sn->width);
        const USHORT *in = bd->unpacked[0];
        USHORT *mean = p->merge + (SIZE_T)y * w;
        UCHAR *count = p->merge_n + (SIZE_T)y * w;
        int x0 = dx < 0 ? -dx : 0, x1 = dx > 0 ? w - dx : w;
        if (!p->merged) { /* the first frame */
            for (int x = 0; x < w; x++) {
                mean[x] = (USHORT)(in[x] << 6);
                count[x] = 1;
            }
            continue;
        }
        for (int x = x0; x < x1; x++) {
            int v = in[x + dx] << 6, d = v - mean[x];
            if (d < p->merge_limit && d > -p->merge_limit) {
                count[x]++;
                mean[x] = (USHORT)(mean[x] + d / (int)count[x]);
            }
        }
    }
}

static void merge_end(struct isp *p)
{
    if (p->merge)
        ExFreePool(p->merge);
    p->merge = NULL;
    p->merged = 0;
}

/* adds a frame; FALSE if the memory for it is not there */
static BOOLEAN merge_add(struct isp *p, const UCHAR *raw, ULONG gain)
{
    const struct sensor *sn = p->sn;
    SIZE_T n = (SIZE_T)sn->width * sn->height;
    if (!p->merge) {
        p->merge = ExAllocatePool2(POOL_FLAG_NON_PAGED, n * 3, 'gMmU');
        if (!p->merge)
            return FALSE;
        p->merge_n = (UCHAR *)(p->merge + n);
        p->merged = 0;
        p->shift_x = p->shift_y = 0;
        projections(p, raw, p->col[0], p->row[0]);
    } else {
        projections(p, raw, p->col[1], p->row[1]);
        p->shift_x = 2 * best_shift(p->col[0], p->col[1], sn->width / 2);
        p->shift_y = 2 * best_shift(p->row[0], p->row[1], sn->height / 2);
    }
    /* what counts as the same: the grain grows with the sensor gain */
    p->merge_limit = (int)(16 + 2 * min(gain / GAIN_1X, 32u)) << 6;
    p->raw = raw;
    ULONG video_h = p->height;
    p->height = sn->height;
    run_pass(p, 4);
    p->height = video_h;
    p->merged++;
    return TRUE;
}

/* one sensor line of the photo's part, black level off, shading and white balance on, mirrored two values each side */
static void photo_load(struct band *bd, int row, SHORT *to, const int k[3])
{
    struct isp *p = bd->isp;
    const struct sensor *sn = p->sn;
    ULONG w = p->photo_w;
    /* outside the sensor: mirrored, which keeps the color pattern */
    ULONG y = row < 0 ? (ULONG)-row : (ULONG)row >= sn->height ? 2 * sn->height - 2 - row : (ULONG)row;
    /* from the merged frames (6 more bits) or the one frame */
    const USHORT *from;
    int scale = 0;
    if (p->merged) {
        from = p->merge + (SIZE_T)y * sn->width + p->photo_x0;
        scale = 6;
    } else {
        pixels_unpack(raw_line(sn, p->raw, y, LINE_STRIDE(sn->width), bd->rows[0]), bd->unpacked[0], sn->width);
        from = bd->unpacked[0] + p->photo_x0;
    }
    for (ULONG part = 0; part < 2; part++) { /* the line has two colors, in turn */
        ULONG x0 = p->photo_x0 + part;
        ULONG c = (y & 1) == sn->red_y ? ((x0 & 1) == sn->red_x ? 0 : 1) : ((x0 & 1) != sn->red_x ? 2 : 1);
        int left = (int)(((LONG64)shading_at(sn, c, p->photo_x0, y) * k[c]) >> 8);
        for (ULONG start = 0; start < w; start += PHOTO_STEP) {
            int right = (int)(((LONG64)shading_at(sn, c, p->photo_x0 + start + PHOTO_STEP, y) * k[c]) >> 8);
            for (ULONG x = start + part; x < start + PHOTO_STEP && x < w; x += 2) {
                int gain = left + (right - left) * (int)(x - start) / PHOTO_STEP;
                to[x + 2] = (SHORT)clamp((int)(((LONG64)((int)from[x] - (BLACK << scale)) * gain) >> (10 + scale)), -1023, 2047);
            }
            left = right;
        }
    }
    to[0] = to[2 + 2];
    to[1] = to[2 + 1];
    to[w + 2] = to[w - 2 + 2];
    to[w + 3] = to[w - 3 + 2];
}

static void photo_lines(struct band *bd, ULONG first, ULONG last)
{
    struct isp *p = bd->isp;
    const struct sensor *sn = p->sn;
    const UCHAR *tone = sn->tuning->tone;
    ULONG w = p->photo_w, h = p->photo_h;
    int k[3] = {(int)(p->wb_r * p->digital / 256 * 1023 / 959), (int)(p->digital * 1023 / 959),
                (int)(p->wb_b * p->digital / 256 * 1023 / 959)};
    int m[9];
    for (ULONG i = 0; i < 9; i++) {
        int unit = i % 4 ? 0 : 1024;
        m[i] = unit + (((p->m[i] - unit) * (int)p->saturation) >> 8);
    }
    int top = (int)p->photo_y0;
    for (int i = -2; i < 2; i++)
        photo_load(bd, top + (int)first + i, bd->ring[(first + i + 5) % 5], k);
    for (ULONG y = first; y < last; y++) {
        photo_load(bd, top + (int)y + 2, bd->ring[(y + 2) % 5], k);
        const SHORT *n2 = bd->ring[(y + 3) % 5] + 2, *n = bd->ring[(y + 4) % 5] + 2, *c = bd->ring[y % 5] + 2;
        const SHORT *s = bd->ring[(y + 1) % 5] + 2, *s2 = bd->ring[(y + 2) % 5] + 2;
        BOOLEAN red_line = ((top + y) & 1) == sn->red_y;
        for (int x = 0; x < (int)w; x++) {
            int here = c[x], side = c[x - 1] + c[x + 1], vertical = n[x] + s[x];
            int diagonal = n[x - 1] + n[x + 1] + s[x - 1] + s[x + 1];
            int side2 = c[x - 2] + c[x + 2], vertical2 = n2[x] + s2[x];
            BOOLEAN chroma_here = (((p->photo_x0 + x) & 1) == sn->red_x) == red_line; /* red or blue, else green */
            int own, green, other; /* own: the color this line has beside green */
            if (chroma_here) {
                own = here;
                green = (4 * here + 2 * (side + vertical) - side2 - vertical2) >> 3;
                other = (12 * here + 4 * diagonal - 3 * (side2 + vertical2)) >> 4;
            } else {
                green = here;
                own = (10 * here + 8 * side - 2 * side2 - 2 * diagonal + vertical2) >> 4;
                other = (10 * here + 8 * vertical - 2 * vertical2 - 2 * diagonal + side2) >> 4;
            }
            int v[3] = {min(red_line ? own : other, 1023), min(green, 1023), min(red_line ? other : own, 1023)};
            for (ULONG i = 0; i < 3; i++)
                bd->prgb[i][x] = tone[clamp((v[0] * m[3 * i] + v[1] * m[3 * i + 1] + v[2] * m[3 * i + 2]) >> 10, 0, 1023)];
        }
        UCHAR *rgb[3] = {bd->prgb[0], bd->prgb[1], bd->prgb[2]};
        pixels_yuv(rgb, p->photo_tmp + (SIZE_T)y * w,
                   y & 1 ? NULL : p->photo_tmp + (SIZE_T)w * h + (SIZE_T)(y / 2) * w, w, p->saturation);
    }
}

/* the finishing pass: from photo_tmp to the app's buffer, scaled if the sensor mode has fewer pixels than asked for */
static void finish_lines(struct isp *p, ULONG first, ULONG last)
{
    ULONG w = p->photo_w, h = p->photo_h, ow = p->out_w, oh = p->out_h;
    const UCHAR *colors = p->photo_tmp + (SIZE_T)w * h;
    for (ULONG y = first; y < last; y++) {
        UCHAR *line = p->out + (SIZE_T)y * ow;
        UCHAR *uv = y & 1 ? NULL : p->out + (SIZE_T)ow * oh + (SIZE_T)(y / 2) * ow;
        if (ow == w && oh == h) {
            const UCHAR *in = p->photo_tmp + (SIZE_T)y * w;
            const UCHAR *up = y ? in - w : in, *down = y + 1 < h ? in + w : in;
            if (p->smooth_y)
                pixels_smooth(up, in, down, line, w, 1, 1, p->smooth_y);
            else
                pixels_sharpen(up, in, down, line, w);
            if (uv) {
                const UCHAR *c = colors + (SIZE_T)(y / 2) * w;
                pixels_smooth(y ? c - w : c, c, y + 2 < h ? c + w : c, uv, w, 2, 2, p->smooth_c);
            }
            continue;
        }
        const UCHAR *in = p->photo_tmp + (SIZE_T)(y * h / oh) * w, *c = colors + (SIZE_T)(y / 2 * h / oh) * w;
        for (ULONG x = 0; x < ow; x++)
            line[x] = in[x * w / ow];
        if (uv)
            for (ULONG x = 0; x < ow; x += 2) {
                ULONG from = (x * w / ow) & ~1u;
                uv[x] = c[from];
                uv[x + 1] = c[from + 1];
            }
    }
}

/* a width x height photo of the frame in raw; FALSE if the memory for it is not there */
static BOOLEAN photo_convert(struct isp *p, const UCHAR *raw, UCHAR *out, ULONG width, ULONG height)
{
    const struct sensor *sn = p->sn;
    p->photo_w = (ULONG)min(sn->width, (ULONG64)sn->height * width / height) & ~15u;
    p->photo_h = (ULONG)min(sn->height, (ULONG64)p->photo_w * height / width) & ~1u;
    p->photo_x0 = (sn->width - p->photo_w) / 2 & ~1u;
    p->photo_y0 = (sn->height - p->photo_h) / 2 & ~1u;
    SIZE_T need = (SIZE_T)p->photo_w * p->photo_h * 3 / 2;
    p->photo_tmp = ExAllocatePool2(POOL_FLAG_NON_PAGED, need, 'hPmU');
    if (!p->photo_tmp)
        return FALSE;
    p->raw = raw;
    p->out = out;
    p->out_w = width;
    p->out_h = height;
    ULONG video_h = p->height;
    p->height = p->photo_h; /* the lines run_pass() hands out */
    run_pass(p, 2);
    int smooth = p->smooth_y;
    if (p->merged > 1)
        p->smooth_y = smooth / 2; /* less grain is left to smooth away */
    p->height = height;
    run_pass(p, 3);
    p->height = video_h;
    p->smooth_y = smooth;
    ExFreePool(p->photo_tmp);
    p->photo_tmp = NULL;
    return TRUE;
}
