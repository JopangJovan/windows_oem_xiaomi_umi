#pragma once
/* Speaker tuning (umi_tune.c): call umi_tune_reset() at the start of a stream, then umi_tune() on every period */
void umi_tune_reset(void);
void umi_tune(s16 *pcm, u32 frames);
