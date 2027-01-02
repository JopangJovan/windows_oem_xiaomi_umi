/*
 * Cameras of the Xiaomi Mi 10 for Windows: an AVStream capture device with three filters, main, ultrawide and front. Our own
 * driver, not made or supported by Qualcomm. The raw frames of the sensor are turned into NV12 here: 2x2 cells to one
 * pixel, not mirrored or turned (the Camera app does that for the screen); the picture processing is in isp.h.
 * The rear cameras have a second, still photo pin; for a photo with flash the two LEDs are lit through our flash
 * driver (a Windows lamp) until the exposure has settled.
 */
#include <ntddk.h>
#include <windef.h>
#include <ntstrsafe.h>
#include <ks.h>
#include <ksmedia.h>
#include <initguid.h>
#include <lamp.h>
#define RESHUB_USE_HELPER_ROUTINES
#include <reshub.h>
#include "camhw.h"

#define TAG 'maCU'
#include "isp.h"
#include "photo.h"

struct device {
    struct cam hw;
    PETHREAD thread;
    KEVENT stop;
    PKSPIN pin;
    ULONG width, height;
    KMUTEX lock;                /* the still pin against the capture thread */
    PKSPIN still;
    BOOLEAN video_run, still_run; /* either pin runs the capture; neither changes while the thread does */
    ULONG still_width, still_height, shot, shot_wait;
    ULONG pulse;             /* flash: frames until the one it lights is ready */
    ULONG64 before_flash;    /* the exposure to go back to */
    ULONG torch_level;       /* brightness before the flash */
    volatile LONG trigger;
    ULONGLONG flash;            /* KSCAMERA_EXTENDEDPROP_FLASH_* chosen by the app */
    HANDLE lamp;                /* open while the LEDs are lit */
    struct isp *isp;
    ULONG frames, kelvin, level;
    /* focus (main camera): contrast of the middle of the picture, climbed from the lens's position to the peak */
    ULONG64 contrast, light;
    ULONG focus, focus_best, focus_start, focus_step, focus_wait, focus_worse, focus_changed, focus_still;
    LONG focus_direction;
    ULONG64 focus_score, focus_locked, light_locked, score_before, focus_sum, focus_origin_score;
    ULONG focus_origin, focus_samples;
    BOOLEAN focusing, focus_turned, sweeping, swept;
    ULONG64 score_low, score_high; /* of the positions of one search */
};

static void lens(struct device *d, ULONG position)
{
    d->focus = position;
    d->focus_wait = 2; /* frames until the picture shows the new position */
    focus_write(d->hw.cci, d->hw.sn, 0x00, position, 2);
}

#define FOCUS_COARSE 0xC00u
#define FOCUS_FINE 0x400u
#define FOCUS_MIDDLE 0x5000u
#define FOCUS_SWEEP 0x1800u /* step of a scan over the whole range */

static void focus_search(struct device *d)
{
    d->focusing = TRUE;
    d->focus_turned = FALSE;
    d->focus_step = FOCUS_COARSE;
    d->focus_start = d->focus_best = d->focus;
    d->focus_origin = d->focus;
    d->focus_score = d->focus_origin_score = 0;
    d->focus_worse = d->focus_samples = 0;
    d->focus_sum = 0;
    d->sweeping = d->swept = FALSE;
    d->score_low = ~0ull;
    d->score_high = 0;
}

/* one more step the current way; FALSE at the end of the lens's range */
static BOOLEAN focus_next(struct device *d, ULONG from)
{
    LONG to = (LONG)from + d->focus_direction * (LONG)d->focus_step;
    to = to < 0 ? 0 : to > FOCUS_MAX ? FOCUS_MAX : to;
    if ((ULONG)to == d->focus)
        return FALSE;
    lens(d, to);
    return TRUE;
}

/* Small steps from where the lens is toward more contrast: coarse steps (the other way if the first way gets no better),
   then fine ones around the best. If all of them look alike (very blurred: no slope to follow), one scan of the whole
   range. Again when the picture has changed and then holds still. */
static void autofocus(struct device *d)
{
    ULONG64 light = d->light, score = light ? d->contrast * 1000 / light : 0;
    d->contrast = d->light = 0;
    if (!d->hw.sn->vaf)
        return;
    ULONG64 before = d->score_before;
    d->score_before = score;
    if (d->focus_wait) {
        d->focus_wait--;
        return;
    }
    if (!d->focusing && !d->focus_step) { /* the first search waits until the exposure has settled */
        if (d->frames >= 14) {
            d->focus_direction = 1;
            focus_search(d);
        }
        return;
    }
    if (!d->focusing) {
        if (!d->focus_locked) {
            d->focus_locked = score + 1;
            d->light_locked = light;
            return;
        }
        BOOLEAN changed = score * 10 < d->focus_locked * 7 || score * 10 > d->focus_locked * 14 ||
                          light * 10 < d->light_locked * 7 || light * 10 > d->light_locked * 14;
        d->focus_changed = changed ? d->focus_changed + 1 : 0;
        d->focus_still = score * 10 > before * 9 && score * 10 < before * 11 ? d->focus_still + 1 : 0;
        /* in the dark the measure is mostly grain: leave the lens alone */
        if (d->level >= 60 && d->focus_changed >= 5 && (d->focus_still >= 3 || d->focus_changed >= 20)) {
            d->focus_changed = 0;
            focus_search(d);
        }
        return;
    }
    d->focus_sum += score; /* two frames a position in dim light, against noise */
    ULONG frames = d->level >= 60 && d->isp->digital <= 512 ? 1 : 2;
    if (++d->focus_samples < frames)
        return;
    score = d->focus_sum / d->focus_samples;
    d->focus_sum = 0;
    d->focus_samples = 0;
    d->score_low = min(d->score_low, score);
    d->score_high = max(d->score_high, score);
    if (d->sweeping) {
        if (score > d->focus_score) {
            d->focus_score = score;
            d->focus_best = d->focus;
        }
        if (d->focus + FOCUS_SWEEP <= FOCUS_MAX) {
            lens(d, d->focus + FOCUS_SWEEP);
            return;
        }
        d->sweeping = FALSE; /* the fine steps around the best of the scan */
        d->focus_step = FOCUS_FINE;
        d->focus_direction = 1;
        d->focus_turned = FALSE;
        d->focus_worse = 0;
        d->focus_start = d->focus_best;
        lens(d, d->focus_best);
        return;
    }
    if (!d->focus_origin_score) {
        d->focus_score = d->focus_origin_score = score + 1;
        if (focus_next(d, d->focus))
            return;
        d->focus_direction = -d->focus_direction;
        if (focus_next(d, d->focus))
            return;
    }
    if (score * 100 > d->focus_score * 104) {
        d->focus_score = score;
        d->focus_best = d->focus;
        d->focus_worse = 0;
    } else {
        d->focus_worse++;
    }
    if (d->focus_worse < 2 && focus_next(d, d->focus))
        return;
    if (d->focus_best == d->focus_start && !d->focus_turned) { /* this way got no better: try the other */
        d->focus_turned = TRUE;
        d->focus_direction = -d->focus_direction;
        d->focus_worse = 0;
        if (focus_next(d, d->focus_start))
            return;
    }
    if (d->focus_step == FOCUS_COARSE) {
        d->focus_step = FOCUS_FINE;
        d->focus_turned = FALSE;
        d->focus_worse = 0;
        d->focus_start = d->focus_best;
        if (focus_next(d, d->focus_best))
            return;
    }
    if (!d->swept && d->level >= 60 && d->score_high * 100 < d->score_low * 112) {
        d->swept = d->sweeping = TRUE;
        d->focus_step = FOCUS_COARSE;
        lens(d, 0);
        return;
    }
    /* only move for a clear gain, and stay at an end of the range only for a very clear one */
    if (d->focus_score * 100 < d->focus_origin_score * 110)
        d->focus_best = d->focus_origin;
    if ((d->focus_best < 0x1000 || d->focus_best > 0xF000) && d->focus_score * 100 < d->focus_origin_score * 130)
        d->focus_best = FOCUS_MIDDLE;
    lens(d, d->focus_best);
    d->focusing = FALSE;
    d->focus_locked = 0;
    d->focus_changed = d->focus_still = 0;
    Log("focus: position %x (frame %u)", d->focus_best, d->frames);
}

/* after each frame: white balance, color matrix, exposure and focus values from the samples of the threads */
static void set_exposure(struct device *d)
{
    ULONG lines, gain;
    exposure_split(d->isp, &lines, &gain);
    if (lines != d->hw.exposure || gain != d->hw.gain) {
        d->hw.exposure = lines;
        d->hw.gain = gain;
        d->hw.vts = max(d->hw.sn->frame_lines, lines + 8); /* a longer frame for a longer exposure */
        if (d->hw.streaming) /* else hw_start() writes it */
            hw_exposure_group(&d->hw);
    }
}

static void control(struct device *d)
{
    struct isp *p = d->isp;
    struct statistics s = {0};
    for (ULONG i = 0; i < WORKERS; i++) {
        struct statistics *b = &p->band[i].s;
        for (ULONG c = 0; c < 3; c++) {
            s.all[c] += b->all[c];
            s.neutral[c] += b->neutral[c];
        }
        s.n_all += b->n_all;
        s.n_neutral += b->n_neutral;
        s.clipped += b->clipped;
        s.n_pixels += b->n_pixels;
        s.contrast += b->contrast;
        s.light += b->light;
        RtlZeroMemory(b, sizeof(*b));
    }
    if (!s.n_all || d->pulse || d->isp->merged) /* a flash or frames being merged: the exposure holds still */
        return;
    d->contrast = s.contrast;
    d->light = s.light;

    /* white balance: from the nearly neutral spots if there are enough, else from everything (gray world) */
    LONG64 r = s.all[0], g = s.all[1], b = s.all[2];
    if (s.n_neutral > s.n_pixels / 20) {
        r = s.neutral[0];
        g = s.neutral[1];
        b = s.neutral[2];
    }
    if (r > 0 && b > 0 && g > 0) {
        ULONG wr = (ULONG)(g * 256 / r), wb = (ULONG)(g * 256 / b);
        wr = wr < 300 ? 300 : wr > 700 ? 700 : wr; /* what daylight to lamp light needs */
        wb = wb < 300 ? 300 : wb > 720 ? 720 : wb;
        if (d->frames < 8) {
            p->wb_r = wr;
            p->wb_b = wb;
        } else {
            p->wb_r = (p->wb_r * 15 + wr) / 16;
            p->wb_b = (p->wb_b * 15 + wb) / 16;
        }
        d->kelvin = color_matrix(p);
    }

    /* exposure: center weighted mean brightness toward middle gray (lower if much is burnt out). Settings show up two
       frames late, so every third frame. */
    LONG64 sum = (s.all[0] * p->wb_r / 256 * 54 + s.all[1] * 183 + s.all[2] * p->wb_b / 256 * 19) / 256;
    ULONG level = sum > 0 ? (ULONG)(sum / s.n_all) : 0;
    level = level * p->digital / 256; /* as the picture shows it */
    d->level = level;
    ULONG target = s.clipped * 25 > s.n_pixels ? 120 : 165;
    if (d->frames++ % 3 != 2)
        return;
    ULONG64 wanted = p->total * target / (level ? level : 1);
    if (wanted > p->total * 4)
        wanted = p->total * 4;
    if (wanted < p->total / 4)
        wanted = p->total / 4;
    ULONG64 diff = wanted > p->total ? wanted - p->total : p->total - wanted;
    if (diff * 12 < p->total)
        return;
    p->total = wanted > p->total * 2 || wanted < p->total / 2 ? wanted : (p->total + wanted) / 2;
    ULONG64 most = (d->hw.sn->fps <= 30 ? 2000000 : 1000000) / d->hw.sn->fps / FLICKER_US * FLICKER_US * (ULONG64)d->hw.sn->max_gain * DIGITAL_MAX / 256, least = 60ull * GAIN_1X;
    p->total = p->total > most ? most : p->total < least ? least : p->total;
    set_exposure(d);
}

/* --- frames to the reader --- */
static BOOLEAN deliver(struct device *d, PKSPIN pin, const UCHAR *raw, LONGLONG *busy)
{
    ULONG size = d->isp->width * d->isp->height * 3 / 2;
    BOOLEAN done = FALSE;
    PKSSTREAM_POINTER p = KsPinGetLeadingEdgeStreamPointer(pin, KSSTREAM_POINTER_STATE_LOCKED);
    if (!p)
        return FALSE; /* nobody waiting for a frame */
    if (p->OffsetOut.Data && p->OffsetOut.Remaining >= size) {
        LONGLONG start = KeQueryPerformanceCounter(NULL).QuadPart;
        convert(d->isp, raw, (UCHAR *)p->OffsetOut.Data);
        *busy += KeQueryPerformanceCounter(NULL).QuadPart - start;
        PKSSTREAM_HEADER h = p->StreamHeader;
        LARGE_INTEGER freq, now = KeQueryPerformanceCounter(&freq);
        h->DataUsed = size;
        h->PresentationTime.Time = (LONGLONG)((now.QuadPart / freq.QuadPart) * 10000000 +
                                              (now.QuadPart % freq.QuadPart) * 10000000 / freq.QuadPart);
        h->PresentationTime.Numerator = h->PresentationTime.Denominator = 1;
        h->Duration = 10000000 / d->hw.sn->fps;
        h->OptionsFlags |= KSSTREAM_HEADER_OPTIONSF_TIMEVALID | KSSTREAM_HEADER_OPTIONSF_DURATIONVALID;
        done = TRUE;
    }
    KsStreamPointerUnlock(p, TRUE);
    return done;
}

/* --- photo flash: the lamp of our flash driver (one user at a time; if the flashlight has it, no flash) --- */
static HANDLE lamp_on(void)
{
    PWSTR list = NULL;
    HANDLE h = NULL;
    if (!NT_SUCCESS(IoGetDeviceInterfaces(&GUID_DEVINTERFACE_LAMP, NULL, 0, &list)) || !list)
        return NULL;
    if (list[0]) {
        UNICODE_STRING name;
        OBJECT_ATTRIBUTES oa;
        IO_STATUS_BLOCK io;
        RtlInitUnicodeString(&name, list);
        InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        NTSTATUS st = ZwCreateFile(&h, FILE_GENERIC_READ | FILE_GENERIC_WRITE, &oa, &io, NULL, 0, 0, FILE_OPEN,
                                   FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
        if (NT_SUCCESS(st)) {
            LAMP_INTENSITY_WHITE full = {100};
            BOOLEAN on = TRUE;
            ZwDeviceIoControlFile(h, NULL, NULL, NULL, &io, IOCTL_LAMP_SET_INTENSITY_WHITE, &full, sizeof(full), NULL, 0);
            st = ZwDeviceIoControlFile(h, NULL, NULL, NULL, &io, IOCTL_LAMP_SET_EMITTING_LIGHT, &on, sizeof(on), NULL, 0);
            if (!NT_SUCCESS(st)) {
                ZwClose(h);
                h = NULL;
            }
        } else {
            h = NULL;
        }
        if (!h)
            Log("flash: no lamp %08x", st);
    }
    ExFreePool(list);
    return h;
}

/* the flash driver's short, brighter light; it switches itself off */
#define IOCTL_UMI_FLASH CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)

static void lamp_off(struct device *d)
{
    if (d->pulse) { /* back to the exposure from before the flash */
        d->pulse = 0;
        d->isp->total = d->before_flash;
        set_exposure(d);
    }
    if (!d->lamp)
        return;
    BOOLEAN off = FALSE;
    IO_STATUS_BLOCK io;
    ZwDeviceIoControlFile(d->lamp, NULL, NULL, NULL, &io, IOCTL_LAMP_SET_EMITTING_LIGHT, &off, sizeof(off), NULL, 0);
    ZwClose(d->lamp);
    d->lamp = NULL;
}

#define SHOT_TIMEOUT 60u /* frames */

/* brightness of the frame just processed, as the picture shows it (control() clears the samples afterwards) */
static ULONG frame_level(struct device *d)
{
    struct isp *p = d->isp;
    LONG64 all[3] = {0};
    ULONG n = 0;
    for (ULONG i = 0; i < WORKERS; i++) {
        for (ULONG c = 0; c < 3; c++)
            all[c] += p->band[i].s.all[c];
        n += p->band[i].s.n_all;
    }
    LONG64 sum = (all[0] * p->wb_r / 256 * 54 + all[1] * 183 + all[2] * p->wb_b / 256 * 19) / 256;
    return sum > 0 && n ? (ULONG)(sum / n) * p->digital / 256 : 0;
}

/* A photo larger than video: the camera stops while it is worked out, so nothing writes into memory meanwhile, and
 * starts again. Returns FALSE if the app has no buffer waiting yet. With d->lock held. */
static BOOLEAN full_photo(struct device *d, const UCHAR *raw, BOOLEAN *restarted)
{
    ULONG size = d->still_width * d->still_height * 3 / 2;
    BOOLEAN done = FALSE;
    PKSSTREAM_POINTER p = KsPinGetLeadingEdgeStreamPointer(d->still, KSSTREAM_POINTER_STATE_LOCKED);
    if (!p)
        return FALSE;
    if (p->OffsetOut.Data && p->OffsetOut.Remaining >= size) {
        hw_stop(&d->hw);
        *restarted = TRUE;
        LARGE_INTEGER freq, began = KeQueryPerformanceCounter(&freq);
        done = photo_convert(d->isp, raw, (UCHAR *)p->OffsetOut.Data, d->still_width, d->still_height);
        LARGE_INTEGER now = KeQueryPerformanceCounter(NULL);
        Log("photo: %ux%u from %ux%u in %u ms", d->still_width, d->still_height, d->hw.sn->width, d->hw.sn->height,
            (ULONG)((now.QuadPart - began.QuadPart) * 1000 / freq.QuadPart));
        if (done) {
            PKSSTREAM_HEADER h = p->StreamHeader;
            h->DataUsed = size;
            h->PresentationTime.Time = (LONGLONG)((now.QuadPart / freq.QuadPart) * 10000000 +
                                                  (now.QuadPart % freq.QuadPart) * 10000000 / freq.QuadPart);
            h->PresentationTime.Numerator = h->PresentationTime.Denominator = 1;
            h->OptionsFlags |= KSSTREAM_HEADER_OPTIONSF_TIMEVALID;
        }
        lamp_off(d); /* after the processing: it brings the old exposure values back */
    }
    KsStreamPointerUnlock(p, done);
    return done;
}

/* after a trigger: light the LEDs if wanted, let the exposure follow, then give one frame to the still pin */
static void still_photo(struct device *d, const UCHAR *raw, LONGLONG *busy, BOOLEAN *restarted)
{
    /* a photo without preview starts the sensor: give exposure and white balance time first */
    if (d->frames >= 15 && InterlockedExchange(&d->trigger, 0) && !d->shot) {
        BOOLEAN dark = d->level < 60 || d->isp->total > 30000ull * 6 * GAIN_1X;
        BOOLEAN flash = (d->flash & KSCAMERA_EXTENDEDPROP_FLASH_ON) || ((d->flash & KSCAMERA_EXTENDEDPROP_FLASH_AUTO) && dark);
        if (flash)
            d->lamp = lamp_on();
        d->shot = 1;
        d->shot_wait = d->lamp ? 18 : 0;
        Log("photo: flash %llx, %s, lamp %s", d->flash, dark ? "dark" : "bright", d->lamp ? "on" : "off");
    }
    if (!d->shot)
        return;
    d->shot++;
    if (d->shot_wait) {
        d->shot_wait--;
        return;
    }
    if (d->focusing && d->shot < SHOT_TIMEOUT - 5)
        return; /* the lens is still looking for the sharpest position */
    if (d->lamp && !d->pulse) { /* metered with the torch light; now the flash, 10/3 as bright, with less exposure */
        IO_STATUS_BLOCK io;
        UCHAR status[2] = {0};
        d->torch_level = frame_level(d);
        NTSTATUS st = ZwDeviceIoControlFile(d->lamp, NULL, NULL, NULL, &io, IOCTL_UMI_FLASH, NULL, 0, status, sizeof(status));
        if (NT_SUCCESS(st)) {
            Log("flash: fired, status %02x %02x, level with torch %u", status[0], status[1], d->torch_level);
            d->before_flash = d->isp->total;
            /* less exposure for the brighter light, but on the safe side: too dark can be made up below, burnt out cannot */
            d->isp->total = d->isp->total / 2;
            set_exposure(d);
            d->pulse = 4;
            return;
        }
        Log("flash: %08x, photo with the torch light", st);
    }
    if (d->pulse > 1) {
        d->pulse--; /* the new exposure shows a few frames later */
        return;
    }
    if (d->pulse == 1) { /* this frame has the flash: bring it to the usual brightness */
        ULONG level = frame_level(d);
        ULONG64 digital = (ULONG64)d->isp->digital * 165 / (level ? level : 1);
        digital = min(digital, (ULONG64)d->isp->digital * 6);
        digital = digital < 256 ? 256 : digital > DIGITAL_MAX ? DIGITAL_MAX : digital;
        Log("flash: level %u with flash, digital gain %u -> %u", level, d->isp->digital, (ULONG)digital);
        d->isp->digital = (ULONG)digital;
    }
    /* dim light without flash: collect several frames first */
    if (!d->lamp && d->still_height > MAX_H && d->isp->smooth_y && d->isp->merged < MERGE_FRAMES && d->shot < SHOT_TIMEOUT - 2 &&
        merge_add(d->isp, raw, d->hw.gain))
        return;
    KeWaitForSingleObject(&d->lock, Executive, KernelMode, FALSE, NULL);
    BOOLEAN done = FALSE;
    if (d->still && d->still_run && d->still_height > MAX_H) {
        done = full_photo(d, raw, restarted);
    } else if (d->still && d->still_run) {
        struct isp *p = d->isp;
        ULONG w = p->width, h = p->height;
        BOOLEAN other = d->still_width != w || d->still_height != h;
        if (other) {
            p->width = d->still_width;
            p->height = d->still_height;
            isp_layout(p);
        }
        done = deliver(d, d->still, raw, busy);
        if (other) {
            p->width = w;
            p->height = h;
            isp_layout(p);
        }
    }
    KeReleaseMutex(&d->lock, FALSE);
    if (done || d->shot > SHOT_TIMEOUT) {
        Log("photo: %s, %u frames merged", done ? "taken" : "no buffer", d->isp->merged);
        merge_end(d->isp);
        d->shot = 0;
        lamp_off(d);
    }
}

static void capture_thread(PVOID context)
{
    struct device *d = context;
    ULONG writing = 0, delivered = 0;
    LogOpen();
    Log("stream %s %ux%u%s", d->hw.sn->name, d->video_run ? d->width : d->still_width,
        d->video_run ? d->height : d->still_height, d->video_run ? "" : " (photo only)");
    ExSetTimerResolution(10000, TRUE);
    /* without preview, a large photo still needs exposure and color: worked out at 1080p */
    BOOLEAN large = d->still_height > MAX_H;
    isp_start(d->isp, d->hw.sn, d->video_run ? d->width : large ? MAX_W : d->still_width,
              d->video_run ? d->height : large ? MAX_H : d->still_height);
    exposure_split(d->isp, &d->hw.exposure, &d->hw.gain);
    d->hw.vts = max(d->hw.sn->frame_lines, d->hw.exposure + 8);
    d->frames = 0;
    LONGLONG busy = 0, began = 0, frequency;
    KeQueryPerformanceCounter((PLARGE_INTEGER)&frequency);
    if (hw_start(&d->hw)) {
        d->contrast = d->light = 0;
        d->focusing = FALSE;
        d->focus_step = d->focus_wait = 0;
        d->focus_locked = d->score_before = 0;
        if (d->hw.sn->vaf)
            lens(d, FOCUS_MIDDLE); /* where the searches start from */
        hw_clear_sof(&d->hw);
        BOOLEAN ok = hw_wait_sof(&d->hw, &d->stop); /* a frame into buffer 0 has begun */
        while (ok) {
            hw_set_buffer(&d->hw, writing ^ 1);
            hw_clear_sof(&d->hw);
            ok = hw_wait_sof(&d->hw, &d->stop);
            if (!ok)
                break;
            ULONG done = writing; /* the writer has moved on to the other buffer */
            writing ^= 1;
            if (d->video_run)
                deliver(d, d->pin, d->hw.buf[done], &busy);
            else
                convert(d->isp, d->hw.buf[done], d->isp->scratch);
            BOOLEAN restarted = FALSE;
            still_photo(d, d->hw.buf[done], &busy, &restarted);
            if (restarted) {
                ok = hw_start(&d->hw);
                if (ok) {
                    if (d->hw.sn->vaf)
                        lens(d, d->focus);
                    hw_clear_sof(&d->hw);
                    ok = hw_wait_sof(&d->hw, &d->stop);
                    writing = 0;
                }
                continue;
            }
            control(d);
            autofocus(d);
            if (!delivered)
                began = KeQueryPerformanceCounter(NULL).QuadPart;
            if (++delivered % 120 == 0 || delivered == 45)
                Log("%u frames: %u us per frame (converting %u us), %u lines, gain %u, digital %u, level %u, wb %u %u, %u K",
                    delivered, (ULONG)((KeQueryPerformanceCounter(NULL).QuadPart - began) * 1000000 / frequency / (delivered - 1)),
                    (ULONG)(busy * 1000000 / frequency / delivered), d->hw.exposure, d->hw.gain, d->isp->digital, d->level,
                    d->isp->wb_r, d->isp->wb_b, d->kelvin);
        }
        lamp_off(d);
        merge_end(d->isp);
        d->shot = 0;
        d->trigger = 0;
        hw_stop(&d->hw);
    }
    isp_end(d->isp);
    Log("stream ends after %u frames", delivered);
    ExSetTimerResolution(0, FALSE);
    if (g_log)
        ZwClose(g_log);
    g_log = NULL;
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static BOOLEAN buffers(struct device *d);

static void stream_stop(struct device *d)
{
    if (!d->thread)
        return;
    KeSetEvent(&d->stop, 0, FALSE);
    KeWaitForSingleObject(d->thread, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(d->thread);
    d->thread = NULL;
}

static NTSTATUS stream_start(struct device *d)
{
    HANDLE h;
    OBJECT_ATTRIBUTES oa;
    if (d->thread)
        return STATUS_SUCCESS;
    if (!buffers(d))
        return STATUS_INSUFFICIENT_RESOURCES;
    if (!d->isp)
        d->isp = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*d->isp), TAG);
    if (!d->isp)
        return STATUS_INSUFFICIENT_RESOURCES;
    KeClearEvent(&d->stop);
    InitializeObjectAttributes(&oa, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    NTSTATUS st = PsCreateSystemThread(&h, THREAD_ALL_ACCESS, &oa, NULL, NULL, capture_thread, d);
    if (!NT_SUCCESS(st))
        return st;
    st = ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&d->thread, NULL);
    ZwClose(h);
    return st;
}

/* --- formats --- */
#define FORMAT_NV12 0x3231564E
#define GUID_NV12 {FORMAT_NV12, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}}

#define VIDEO_RANGE(W, H, FPS)                                                                                             \
    {                                                                                                                  \
        {sizeof(KS_DATARANGE_VIDEO), 0, (W) * (H) * 3 / 2, 0, {STATIC_KSDATAFORMAT_TYPE_VIDEO}, GUID_NV12,            \
         {STATIC_KSDATAFORMAT_SPECIFIER_VIDEOINFO}},                                                                   \
        TRUE, FALSE, 0, 0,                                                                                             \
        {{STATIC_KSDATAFORMAT_SPECIFIER_VIDEOINFO}, 0, {(W), (H)}, {(W), (H)}, {(W), (H)}, 0, 0, 0, 0,                 \
         {(W), (H)}, {(W), (H)}, 0, 0, 0, 0, 0, 0, 10000000 / (FPS), 10000000 / (FPS), (W) * (H) * 12 * (FPS), (W) * (H) * 12 * (FPS)},                \
        {{0, 0, 0, 0}, {0, 0, 0, 0}, (W) * (H) * 12 * (FPS), 0, 10000000 / (FPS),                                                   \
         {sizeof(KS_BITMAPINFOHEADER), (W), (H), 1, 12, FORMAT_NV12, (W) * (H) * 3 / 2, 0, 0, 0, 0}}                   \
    }

static const KS_DATARANGE_VIDEO range_1080 = VIDEO_RANGE(1920, 1080, 30);
static const KS_DATARANGE_VIDEO range_720 = VIDEO_RANGE(1280, 720, 30);
static const KS_DATARANGE_VIDEO range_1080_60 = VIDEO_RANGE(1920, 1080, 60);
static const KS_DATARANGE_VIDEO range_720_60 = VIDEO_RANGE(1280, 720, 60);
static const PKSDATARANGE ranges[] = {(PKSDATARANGE)&range_1080, (PKSDATARANGE)&range_720};
/* the ultrawide's binned mode (1052x592 color cells at 16:9) also runs at 60; 1080p from it is scaled up */
static const PKSDATARANGE ranges_uw[] = {(PKSDATARANGE)&range_1080, (PKSDATARANGE)&range_720,
                                         (PKSDATARANGE)&range_1080_60, (PKSDATARANGE)&range_720_60};
/* the front sensor mode has 1296x970 color cells: its 1080p is scaled up */
static const PKSDATARANGE ranges_front[] = {(PKSDATARANGE)&range_720, (PKSDATARANGE)&range_1080};

/* photos at the sensors' full resolution, the first one is what apps pick */
static const KS_DATARANGE_VIDEO range_photo_uw = VIDEO_RANGE(4160, 3120, 10);
static const KS_DATARANGE_VIDEO range_photo_main = VIDEO_RANGE(4864, 2736, 10);
static const PKSDATARANGE ranges_still_uw[] = {(PKSDATARANGE)&range_photo_uw, (PKSDATARANGE)&range_1080,
                                               (PKSDATARANGE)&range_720};
static const PKSDATARANGE ranges_still_main[] = {(PKSDATARANGE)&range_photo_main, (PKSDATARANGE)&range_1080,
                                                 (PKSDATARANGE)&range_720};

static BOOLEAN known_size(ULONG pin, LONG width, LONG height)
{
    const KS_DATARANGE_VIDEO *all[] = {&range_1080, &range_720, &range_photo_uw, &range_photo_main};
    for (ULONG i = 0; i < (pin == 1 ? 4u : 2u); i++) /* pin 1: the still pin */
        if (all[i]->VideoInfoHeader.bmiHeader.biWidth == width && all[i]->VideoInfoHeader.bmiHeader.biHeight == height)
            return TRUE;
    return FALSE;
}

static NTSTATUS intersect(PVOID filter, PIRP irp, PKSP_PIN pin, PKSDATARANGE caller, PKSDATARANGE ours, ULONG size,
                          PVOID data, PULONG used)
{
    UNREFERENCED_PARAMETER(filter);
    UNREFERENCED_PARAMETER(irp);
    UNREFERENCED_PARAMETER(pin);
    const KS_DATARANGE_VIDEO *mine = (const KS_DATARANGE_VIDEO *)ours, *theirs = (const KS_DATARANGE_VIDEO *)caller;
    if (caller->FormatSize < sizeof(KS_DATARANGE_VIDEO))
        return STATUS_NO_MATCH;
    if (theirs->VideoInfoHeader.bmiHeader.biWidth != mine->VideoInfoHeader.bmiHeader.biWidth ||
        theirs->VideoInfoHeader.bmiHeader.biHeight != mine->VideoInfoHeader.bmiHeader.biHeight ||
        theirs->VideoInfoHeader.AvgTimePerFrame != mine->VideoInfoHeader.AvgTimePerFrame)
        return STATUS_NO_MATCH;
    ULONG need = sizeof(KS_DATAFORMAT_VIDEOINFOHEADER);
    *used = need;
    if (!size)
        return STATUS_BUFFER_OVERFLOW;
    if (size < need)
        return STATUS_BUFFER_TOO_SMALL;
    KS_DATAFORMAT_VIDEOINFOHEADER *f = data;
    f->DataFormat = mine->DataRange;
    f->DataFormat.FormatSize = need;
    f->VideoInfoHeader = mine->VideoInfoHeader;
    return STATUS_SUCCESS;
}


/* --- flash and photo trigger (properties of the rear filters) --- */
#define PIN_STILL 1u

struct extended {
    KSCAMERA_EXTENDEDPROP_HEADER h;
    KSCAMERA_EXTENDEDPROP_VALUE v;
};
#define FLASH_CAPS (KSCAMERA_EXTENDEDPROP_FLASH_ON | KSCAMERA_EXTENDEDPROP_FLASH_AUTO)

static struct device *irp_device(PIRP irp)
{
    PKSFILTER f = KsGetFilterFromIrp(irp);
    return f ? KsFilterGetDevice(f)->Context : NULL;
}

static NTSTATUS flash_get(PIRP irp, PKSIDENTIFIER property, PVOID data)
{
    UNREFERENCED_PARAMETER(property);
    struct device *d = irp_device(irp);
    struct extended *e = data;
    if (!d)
        return STATUS_INVALID_DEVICE_REQUEST;
    /* the camera service asks for the size first, which the kernel streaming code leaves to us */
    ULONG room = IoGetCurrentIrpStackLocation(irp)->Parameters.DeviceIoControl.OutputBufferLength;
    if (room < sizeof(*e)) {
        irp->IoStatus.Information = sizeof(*e);
        return room ? STATUS_BUFFER_TOO_SMALL : STATUS_BUFFER_OVERFLOW;
    }
    RtlZeroMemory(e, sizeof(*e));
    e->h.Version = 1;
    e->h.PinId = KSCAMERA_EXTENDEDPROP_FILTERSCOPE;
    e->h.Size = sizeof(*e);
    e->h.Flags = d->flash;
    e->h.Capability = FLASH_CAPS;
    irp->IoStatus.Information = sizeof(*e);
    return STATUS_SUCCESS;
}

static NTSTATUS flash_set(PIRP irp, PKSIDENTIFIER property, PVOID data)
{
    UNREFERENCED_PARAMETER(property);
    struct device *d = irp_device(irp);
    const struct extended *e = data;
    if (!d || IoGetCurrentIrpStackLocation(irp)->Parameters.DeviceIoControl.OutputBufferLength < sizeof(*e) ||
        (e->h.Flags & ~(ULONGLONG)FLASH_CAPS))
        return STATUS_INVALID_PARAMETER;
    d->flash = e->h.Flags;
    return STATUS_SUCCESS;
}

#define PHOTO_CAPS (KS_VideoControlFlag_ExternalTriggerEnable | KS_VideoControlFlag_Trigger)

static NTSTATUS photo_caps(PIRP irp, PKSIDENTIFIER property, PVOID data)
{
    const KSPROPERTY_VIDEOCONTROL_CAPS_S *in = (const void *)property;
    KSPROPERTY_VIDEOCONTROL_CAPS_S *out = data;
    ULONG pin = in->StreamIndex;
    out->StreamIndex = pin;
    out->VideoControlCaps = pin == PIN_STILL ? PHOTO_CAPS : 0;
    irp->IoStatus.Information = sizeof(*out);
    return STATUS_SUCCESS;
}

static NTSTATUS photo_mode_get(PIRP irp, PKSIDENTIFIER property, PVOID data)
{
    const KSPROPERTY_VIDEOCONTROL_MODE_S *in = (const void *)property;
    KSPROPERTY_VIDEOCONTROL_MODE_S *out = data;
    ULONG pin = in->StreamIndex;
    out->StreamIndex = pin;
    out->Mode = 0;
    irp->IoStatus.Information = sizeof(*out);
    return STATUS_SUCCESS;
}

static NTSTATUS photo_mode_set(PIRP irp, PKSIDENTIFIER property, PVOID data)
{
    UNREFERENCED_PARAMETER(data);
    const KSPROPERTY_VIDEOCONTROL_MODE_S *in = (const void *)property;
    struct device *d = irp_device(irp);
    if (!d || in->StreamIndex != PIN_STILL)
        return STATUS_INVALID_PARAMETER;
    if (in->Mode & KS_VideoControlFlag_Trigger)
        InterlockedExchange(&d->trigger, 1);
    return STATUS_SUCCESS;
}

static const KSPROPERTY_ITEM flash_items[] = {{
    .PropertyId = KSPROPERTY_CAMERACONTROL_EXTENDED_FLASHMODE,
    .GetPropertyHandler = flash_get, .SetPropertyHandler = flash_set,
    .MinProperty = sizeof(KSPROPERTY),
}};
static const KSPROPERTY_ITEM photo_items[] = {
    {.PropertyId = KSPROPERTY_VIDEOCONTROL_CAPS, .GetPropertyHandler = photo_caps,
     .MinProperty = sizeof(KSPROPERTY_VIDEOCONTROL_CAPS_S), .MinData = sizeof(KSPROPERTY_VIDEOCONTROL_CAPS_S)},
    {.PropertyId = KSPROPERTY_VIDEOCONTROL_MODE, .GetPropertyHandler = photo_mode_get, .SetPropertyHandler = photo_mode_set,
     .MinProperty = sizeof(KSPROPERTY_VIDEOCONTROL_MODE_S), .MinData = sizeof(KSPROPERTY_VIDEOCONTROL_MODE_S)},
};
static const GUID extended_set = {STATIC_KSPROPERTYSETID_ExtendedCameraControl};
static const GUID videocontrol_set = {STATIC_PROPSETID_VIDCAP_VIDEOCONTROL};
static const KSPROPERTY_SET rear_sets[] = {
    {&extended_set, SIZEOF_ARRAY(flash_items), flash_items, 0, NULL},
    {&videocontrol_set, SIZEOF_ARRAY(photo_items), photo_items, 0, NULL},
};
DEFINE_KSAUTOMATION_TABLE(rear_automation){DEFINE_KSAUTOMATION_PROPERTIES(rear_sets), DEFINE_KSAUTOMATION_METHODS_NULL,
                                           DEFINE_KSAUTOMATION_EVENTS_NULL};

/* --- pin --- */
/* the reference strings of the two filters (the same in the INF): {5B0C8F2E-...2D11} ultrawide, ...2D12 front */
static const GUID filter_name = {0x5b0c8f2e, 0x6f0b, 0x4e0b, {0x9c, 0x5d, 0x8a, 0x1f, 0x3c, 0x7e, 0x2d, 0x11}};
static const GUID front_name = {0x5b0c8f2e, 0x6f0b, 0x4e0b, {0x9c, 0x5d, 0x8a, 0x1f, 0x3c, 0x7e, 0x2d, 0x12}};
static const GUID main_name = {0x5b0c8f2e, 0x6f0b, 0x4e0b, {0x9c, 0x5d, 0x8a, 0x1f, 0x3c, 0x7e, 0x2d, 0x13}};
static const GUID macro_name = {0x5b0c8f2e, 0x6f0b, 0x4e0b, {0x9c, 0x5d, 0x8a, 0x1f, 0x3c, 0x7e, 0x2d, 0x14}};
static const GUID depth_name = {0x5b0c8f2e, 0x6f0b, 0x4e0b, {0x9c, 0x5d, 0x8a, 0x1f, 0x3c, 0x7e, 0x2d, 0x15}};

/* one capture thread for both pins, restarted when the video pin comes or goes (the picture size may change) */
static NTSTATUS stream_update(struct device *d, BOOLEAN video, BOOLEAN still)
{
    if (video != d->video_run || !(video || still))
        stream_stop(d);
    d->video_run = video;
    d->still_run = still;
    return video || still ? stream_start(d) : STATUS_SUCCESS;
}

static NTSTATUS pin_create(PKSPIN pin, PIRP irp)
{
    struct device *d = KsGetDevice(pin)->Context;
    UNREFERENCED_PARAMETER(irp);
    const KS_DATAFORMAT_VIDEOINFOHEADER *f = (const KS_DATAFORMAT_VIDEOINFOHEADER *)pin->ConnectionFormat;
    if (!f || f->DataFormat.FormatSize < sizeof(*f) ||
        !known_size(pin->Id, f->VideoInfoHeader.bmiHeader.biWidth, f->VideoInfoHeader.bmiHeader.biHeight))
        return STATUS_INVALID_PARAMETER;
    if (pin->Id == PIN_STILL) {
        if (d->still)
            return STATUS_DEVICE_BUSY;
        KeWaitForSingleObject(&d->lock, Executive, KernelMode, FALSE, NULL);
        d->still = pin;
        d->still_run = FALSE;
        d->still_width = f->VideoInfoHeader.bmiHeader.biWidth;
        d->still_height = f->VideoInfoHeader.bmiHeader.biHeight;
        if (!d->pin)
            d->hw.sn = IsEqualGUID(KsPinGetParentFilter(pin)->Descriptor->ReferenceGuid, &main_name) ? &sensor_main : &sensor_uw;
        KeReleaseMutex(&d->lock, FALSE);
        pin->Context = d;
        return STATUS_SUCCESS;
    }
    if (d->pin)
        return STATUS_DEVICE_BUSY;
    d->pin = pin;
    const GUID *filter = KsPinGetParentFilter(pin)->Descriptor->ReferenceGuid;
    d->hw.sn = IsEqualGUID(filter, &macro_name) ? &sensor_macro : IsEqualGUID(filter, &depth_name) ? &sensor_depth :
               IsEqualGUID(filter, &front_name) ? &sensor_front : IsEqualGUID(filter, &main_name) ? &sensor_main : f->VideoInfoHeader.AvgTimePerFrame < 250000 ? &sensor_uw60 : &sensor_uw;
    d->width = f->VideoInfoHeader.bmiHeader.biWidth;
    d->height = f->VideoInfoHeader.bmiHeader.biHeight;
    pin->Context = d;
    return STATUS_SUCCESS;
}

static NTSTATUS pin_close(PKSPIN pin, PIRP irp)
{
    struct device *d = pin->Context;
    UNREFERENCED_PARAMETER(irp);
    if (d && d->still == pin) {
        stream_update(d, d->video_run, FALSE);
        KeWaitForSingleObject(&d->lock, Executive, KernelMode, FALSE, NULL);
        d->still = NULL;
        KeReleaseMutex(&d->lock, FALSE);
    }
    if (d && d->pin == pin) {
        stream_update(d, FALSE, d->still_run);
        d->pin = NULL;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS pin_process(PKSPIN pin)
{
    UNREFERENCED_PARAMETER(pin);
    return STATUS_PENDING; /* the capture thread takes the frames itself */
}

static NTSTATUS pin_set_state(PKSPIN pin, KSSTATE to, KSSTATE from)
{
    struct device *d = pin->Context;
    UNREFERENCED_PARAMETER(from);
    if (pin->Id == PIN_STILL)
        return stream_update(d, d->video_run, to == KSSTATE_RUN);
    return stream_update(d, to == KSSTATE_RUN, d->still_run);
}

static const KSPIN_DISPATCH pin_dispatch = {
    .Create = pin_create,
    .Close = pin_close,
    .Process = pin_process,
    .SetDeviceState = pin_set_state,
};

DECLARE_SIMPLE_FRAMING_EX(framing, STATIC_KSMEMORY_TYPE_KERNEL_NONPAGED,
                          KSALLOCATOR_REQUIREMENTF_SYSTEM_MEMORY | KSALLOCATOR_REQUIREMENTF_PREFERENCES_ONLY, 4, 0,
                          1280 * 720 * 3 / 2, 1920 * 1080 * 3 / 2);

DECLARE_SIMPLE_FRAMING_EX(framing_still, STATIC_KSMEMORY_TYPE_KERNEL_NONPAGED,
                          KSALLOCATOR_REQUIREMENTF_SYSTEM_MEMORY | KSALLOCATOR_REQUIREMENTF_PREFERENCES_ONLY, 2, 0,
                          1280 * 720 * 3 / 2, 4864 * 2736 * 3 / 2);

static const GUID capture_pin_name = {STATIC_PINNAME_VIDEO_CAPTURE};
static const GUID still_pin_name = {STATIC_PINNAME_IMAGE};

static const KSPIN_DESCRIPTOR_EX pins[] = {{
    .Dispatch = &pin_dispatch,
    .PinDescriptor = {
        .DataRangesCount = SIZEOF_ARRAY(ranges),
        .DataRanges = ranges,
        .DataFlow = KSPIN_DATAFLOW_OUT,
        .Communication = KSPIN_COMMUNICATION_BOTH,
        .Category = &capture_pin_name,
        .Name = &capture_pin_name,
    },
    .Flags = KSPIN_FLAG_DO_NOT_INITIATE_PROCESSING,
    .InstancesPossible = 1,
    .InstancesNecessary = 0,
    .AllocatorFraming = &framing,
    .IntersectHandler = intersect,
}, {
    .Dispatch = &pin_dispatch,
    .PinDescriptor = {
        .DataRangesCount = SIZEOF_ARRAY(ranges_still_main),
        .DataRanges = ranges_still_main,
        .DataFlow = KSPIN_DATAFLOW_OUT,
        .Communication = KSPIN_COMMUNICATION_BOTH,
        .Category = &still_pin_name,
        .Name = &still_pin_name,
    },
    .Flags = KSPIN_FLAG_DO_NOT_INITIATE_PROCESSING,
    .InstancesPossible = 1,
    .InstancesNecessary = 0,
    .AllocatorFraming = &framing_still,
    .IntersectHandler = intersect,
}};

static const KSPIN_DESCRIPTOR_EX pins_uw[] = {{
    .Dispatch = &pin_dispatch,
    .PinDescriptor = {
        .DataRangesCount = SIZEOF_ARRAY(ranges_uw),
        .DataRanges = ranges_uw,
        .DataFlow = KSPIN_DATAFLOW_OUT,
        .Communication = KSPIN_COMMUNICATION_BOTH,
        .Category = &capture_pin_name,
        .Name = &capture_pin_name,
    },
    .Flags = KSPIN_FLAG_DO_NOT_INITIATE_PROCESSING,
    .InstancesPossible = 1,
    .InstancesNecessary = 0,
    .AllocatorFraming = &framing,
    .IntersectHandler = intersect,
}, {
    .Dispatch = &pin_dispatch,
    .PinDescriptor = {
        .DataRangesCount = SIZEOF_ARRAY(ranges_still_uw),
        .DataRanges = ranges_still_uw,
        .DataFlow = KSPIN_DATAFLOW_OUT,
        .Communication = KSPIN_COMMUNICATION_BOTH,
        .Category = &still_pin_name,
        .Name = &still_pin_name,
    },
    .Flags = KSPIN_FLAG_DO_NOT_INITIATE_PROCESSING,
    .InstancesPossible = 1,
    .InstancesNecessary = 0,
    .AllocatorFraming = &framing_still,
    .IntersectHandler = intersect,
}};

static const KSPIN_DESCRIPTOR_EX pins_front[] = {{
    .Dispatch = &pin_dispatch,
    .PinDescriptor = {
        .DataRangesCount = SIZEOF_ARRAY(ranges_front),
        .DataRanges = ranges_front,
        .DataFlow = KSPIN_DATAFLOW_OUT,
        .Communication = KSPIN_COMMUNICATION_BOTH,
        .Category = &capture_pin_name,
        .Name = &capture_pin_name,
    },
    .Flags = KSPIN_FLAG_DO_NOT_INITIATE_PROCESSING,
    .InstancesPossible = 1,
    .InstancesNecessary = 0,
    .AllocatorFraming = &framing,
    .IntersectHandler = intersect,
}};

static const GUID categories[] = {
    {STATIC_KSCATEGORY_VIDEO},
    {STATIC_KSCATEGORY_CAPTURE},
    {STATIC_KSCATEGORY_VIDEO_CAMERA},
};

static const KSFILTER_DESCRIPTOR filter = {
    .Version = KSFILTER_DESCRIPTOR_VERSION,
    .ReferenceGuid = &filter_name,
    .AutomationTable = &rear_automation,
    .PinDescriptorsCount = SIZEOF_ARRAY(pins_uw),
    .PinDescriptorSize = sizeof(KSPIN_DESCRIPTOR_EX),
    .PinDescriptors = pins_uw,
    .CategoriesCount = SIZEOF_ARRAY(categories),
    .Categories = categories,
};

static const KSFILTER_DESCRIPTOR filter_front = {
    .Version = KSFILTER_DESCRIPTOR_VERSION,
    .ReferenceGuid = &front_name,
    .PinDescriptorsCount = SIZEOF_ARRAY(pins_front),
    .PinDescriptorSize = sizeof(KSPIN_DESCRIPTOR_EX),
    .PinDescriptors = pins_front,
    .CategoriesCount = SIZEOF_ARRAY(categories),
    .Categories = categories,
};
static const KSFILTER_DESCRIPTOR filter_depth = {
    .Version = KSFILTER_DESCRIPTOR_VERSION,
    .ReferenceGuid = &depth_name,
    .PinDescriptorsCount = SIZEOF_ARRAY(pins_front),
    .PinDescriptorSize = sizeof(KSPIN_DESCRIPTOR_EX),
    .PinDescriptors = pins_front,
    .CategoriesCount = SIZEOF_ARRAY(categories),
    .Categories = categories,
};
static const KSFILTER_DESCRIPTOR filter_macro = {
    .Version = KSFILTER_DESCRIPTOR_VERSION,
    .ReferenceGuid = &macro_name,
    .PinDescriptorsCount = SIZEOF_ARRAY(pins_front),
    .PinDescriptorSize = sizeof(KSPIN_DESCRIPTOR_EX),
    .PinDescriptors = pins_front,
    .CategoriesCount = SIZEOF_ARRAY(categories),
    .Categories = categories,
};

static const KSFILTER_DESCRIPTOR filter_main = {
    .Version = KSFILTER_DESCRIPTOR_VERSION,
    .ReferenceGuid = &main_name,
    .AutomationTable = &rear_automation,
    .PinDescriptorsCount = SIZEOF_ARRAY(pins),
    .PinDescriptorSize = sizeof(KSPIN_DESCRIPTOR_EX),
    .PinDescriptors = pins,
    .CategoriesCount = SIZEOF_ARRAY(categories),
    .Categories = categories,
};

/* --- device --- */
/* two frame buffers below 4 GB, cached (the thread invalidates before it reads); kept once allocated */
static BOOLEAN buffers(struct device *d)
{
    PHYSICAL_ADDRESS low = {0}, high = {0}, none = {0};
    high.QuadPart = 0xFFFFFFFF;
    for (ULONG i = 0; i < 2; i++) {
        if (!d->hw.buf[i]) {
            d->hw.buf[i] = MmAllocateContiguousMemorySpecifyCache(BUFFER_BYTES, low, high, none, MmCached);
            if (d->hw.buf[i])
                d->hw.iova[i] = (ULONG)MmGetPhysicalAddress(d->hw.buf[i]).QuadPart;
        }
    }
    return d->hw.buf[0] && d->hw.buf[1];
}

static void open_connections(struct device *d, PCM_RESOURCE_LIST list)
{
    DECLARE_UNICODE_STRING_SIZE(name, RESOURCE_HUB_PATH_SIZE);
    if (!list || !list->Count)
        return;
    PCM_PARTIAL_RESOURCE_LIST p = &list->List[0].PartialResourceList;
    for (ULONG i = 0; i < p->Count && d->hw.connections < SWITCHES; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r = &p->PartialDescriptors[i];
        OBJECT_ATTRIBUTES oa;
        IO_STATUS_BLOCK io;
        if (r->Type != CmResourceTypeConnection)
            continue;
        if (!NT_SUCCESS(RESOURCE_HUB_CREATE_PATH_FROM_ID(&name, r->u.Connection.IdLowPart, r->u.Connection.IdHighPart)))
            break;
        InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        NTSTATUS st = ZwCreateFile(&d->hw.spmi[d->hw.connections], FILE_GENERIC_READ | FILE_GENERIC_WRITE, &oa, &io, NULL,
                                   0, 0, FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
        if (!NT_SUCCESS(st)) {
            Log("connection %u: open failed %08x", d->hw.connections, st);
            break;
        }
        d->hw.connections++;
    }
}

static void release(struct device *d)
{
    stream_stop(d);
    if (d->isp)
        ExFreePool(d->isp);
    d->isp = NULL;
    while (d->hw.connections)
        ZwClose(d->hw.spmi[--d->hw.connections]);
    for (ULONG i = 0; i < 2; i++) {
        if (d->hw.buf[i])
            MmFreeContiguousMemory(d->hw.buf[i]);
        d->hw.buf[i] = NULL;
    }
}

static NTSTATUS device_add(PKSDEVICE ks)
{
    struct device *d = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*d), TAG);
    if (!d)
        return STATUS_INSUFFICIENT_RESOURCES;
    KeInitializeEvent(&d->stop, NotificationEvent, FALSE);
    KeInitializeMutex(&d->lock, 0);
    ks->Context = d;
    KsAcquireDevice(ks);
    NTSTATUS st = KsAddItemToObjectBag(ks->Bag, d, ExFreePool);
    KsReleaseDevice(ks);
    if (!NT_SUCCESS(st))
        ExFreePool(d);
    return st;
}

static NTSTATUS device_start(PKSDEVICE ks, PIRP irp, PCM_RESOURCE_LIST translated, PCM_RESOURCE_LIST raw)
{
    struct device *d = ks->Context;
    UNREFERENCED_PARAMETER(irp);
    UNREFERENCED_PARAMETER(raw);
    release(d); /* in case of a restart */
    d->hw.sn = &sensor_uw;
    LogOpen();
    open_connections(d, translated);
    buffers(d); /* early, while large blocks are easier to get; tried again at a stream start */
    Log("device start: %u connections, buffers %p %p", d->hw.connections, d->hw.buf[0], d->hw.buf[1]);
    if (g_log)
        ZwClose(g_log);
    g_log = NULL;
    return STATUS_SUCCESS;
}

static void device_stop(PKSDEVICE ks, PIRP irp)
{
    UNREFERENCED_PARAMETER(irp);
    release(ks->Context);
}

static const KSDEVICE_DISPATCH device_dispatch = {
    .Add = device_add,
    .Start = device_start,
    .Stop = device_stop,
    .Remove = device_stop,
};

static const KSFILTER_DESCRIPTOR *const filters[] = {&filter_main, &filter, &filter_front, &filter_macro, &filter_depth};
static const KSDEVICE_DESCRIPTOR device_descriptor = {
    .Dispatch = &device_dispatch,
    .FilterDescriptorsCount = SIZEOF_ARRAY(filters),
    .FilterDescriptors = filters,
    .Version = KSDEVICE_DESCRIPTOR_VERSION,
};

DRIVER_INITIALIZE DriverEntry;
NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    return KsInitializeDriver(driver, registry, &device_descriptor);
}
