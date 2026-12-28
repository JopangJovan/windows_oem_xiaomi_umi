/* Generated from dsi-panel-j2-p2-1-38-0c-0a (this phone: androidboot panel name). Each entry: length, bytes.
 * C8/C9/B3 are factory gamma, different in every panel (Linux reads them from the panel flash): never send the generic tables. */
#pragma once
static const UCHAR kHz60[] = { 3, 240, 90, 90, 2, 83, 32, 2, 176, 5, 2, 177, 32, 3, 240, 165, 165 };
static const UCHAR kHz90[] = { 3, 240, 90, 90, 2, 83, 48, 2, 176, 5, 2, 177, 16, 3, 240, 165, 165 };
static BOOLEAN PanelHz(UMI_DSI *s, ULONG hz) { const UCHAR *p, *e; if (hz != 60 && hz != 90) return FALSE; p = hz == 90 ? kHz90 : kHz60; e = p + (hz == 90 ? sizeof kHz90 : sizeof kHz60); BOOLEAN ok = TRUE;
    while (p < e) { ok &= DsiWrite(s, p + 1, p[0]); p += p[0] + 1; } return ok; }      /* always run to the end: the last command locks the panel's registers again */
