/* HDR10 on the panel: the pipe fetches 10-bit PQ BT.2020; the mixer's color block turns PQ back into light (IGC, 1.0 =
 * 250 nits, the panel's white), changes BT.2020 to the panel's P3 colors (PCC) and encodes gamma 2.2 again (GC).
 * Register layout as in Xiaomi's kernel (techpack/display, DSPP of DPU 6.0). */
/* night light, as gains per channel (1.0 = 0x8000): on the picture's encoded values and on light */
static ULONG g_NightEnc[3] = {0x8000, 0x8000, 0x8000}, g_NightLin[3] = {0x8000, 0x8000, 0x8000};

static const USHORT kPqToLinear[256] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1,
    1, 1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4,
    5, 5, 6, 6, 7, 7, 8, 9, 10, 11, 12, 13,
    14, 15, 16, 17, 19, 20, 22, 23, 25, 27, 29, 31,
    33, 35, 37, 40, 42, 45, 48, 51, 54, 57, 61, 65,
    68, 72, 77, 81, 86, 90, 95, 101, 106, 112, 118, 124,
    131, 138, 145, 153, 160, 169, 177, 186, 195, 205, 215, 226,
    236, 248, 260, 272, 285, 298, 312, 327, 342, 358, 374, 391,
    409, 428, 447, 467, 488, 509, 531, 555, 579, 604, 630, 657,
    686, 715, 745, 777, 810, 844, 879, 916, 954, 994, 1035, 1077,
    1122, 1168, 1215, 1265, 1316, 1369, 1424, 1482, 1541, 1603, 1666, 1733,
    1801, 1873, 1946, 2023, 2102, 2185, 2270, 2359, 2450, 2545, 2644, 2746,
    2852, 2962, 3076, 3193, 3316, 3442, 3574, 3710, 3851, 3997, 4095, 4095,
    4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095,
    4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095,
    4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095,
    4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095,
    4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095,
    4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095,
    4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095,
    4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095, 4095,
    4095, 4095, 4095, 4095,
};
static const ULONG kLinearToPanel[512] = {
    0x002c0000, 0x0048003c, 0x005b0052, 0x006a0063, 0x00770071, 0x0082007d, 0x008d0088, 0x00960091, 0x009f009b, 0x00a700a3, 0x00af00ab, 0x00b600b3,
    0x00bd00ba, 0x00c400c1, 0x00cb00c7, 0x00d100ce, 0x00d700d4, 0x00dd00da, 0x00e200df, 0x00e800e5, 0x00ed00ea, 0x00f200f0, 0x00f700f5, 0x00fc00fa,
    0x010100ff, 0x01060103, 0x010a0108, 0x010f010d, 0x01130111, 0x01180116, 0x011c011a, 0x0120011e, 0x01240122, 0x01280126, 0x012c012a, 0x0130012e,
    0x01340132, 0x01380136, 0x013c013a, 0x013f013e, 0x01430141, 0x01470145, 0x014a0148, 0x014e014c, 0x0151014f, 0x01550153, 0x01580156, 0x015b015a,
    0x015f015d, 0x01620160, 0x01650164, 0x01680167, 0x016b016a, 0x016f016d, 0x01720170, 0x01750173, 0x01780176, 0x017b0179, 0x017e017c, 0x0181017f,
    0x01840182, 0x01870185, 0x01890188, 0x018c018b, 0x018f018e, 0x01920191, 0x01950193, 0x01970196, 0x019a0199, 0x019d019c, 0x01a0019e, 0x01a201a1,
    0x01a501a4, 0x01a801a6, 0x01aa01a9, 0x01ad01ab, 0x01af01ae, 0x01b201b1, 0x01b401b3, 0x01b701b6, 0x01b901b8, 0x01bc01bb, 0x01be01bd, 0x01c101c0,
    0x01c301c2, 0x01c601c4, 0x01c801c7, 0x01ca01c9, 0x01cd01cc, 0x01cf01ce, 0x01d201d0, 0x01d401d3, 0x01d601d5, 0x01d901d7, 0x01db01da, 0x01dd01dc,
    0x01df01de, 0x01e201e0, 0x01e401e3, 0x01e601e5, 0x01e801e7, 0x01ea01e9, 0x01ed01ec, 0x01ef01ee, 0x01f101f0, 0x01f301f2, 0x01f501f4, 0x01f701f6,
    0x01fa01f9, 0x01fc01fb, 0x01fe01fd, 0x020001ff, 0x02020201, 0x02040203, 0x02060205, 0x02080207, 0x020a0209, 0x020c020b, 0x020e020d, 0x0210020f,
    0x02120211, 0x02140213, 0x02160215, 0x02180217, 0x021a0219, 0x021c021b, 0x021e021d, 0x0220021f, 0x02220221, 0x02240223, 0x02260225, 0x02280227,
    0x022a0229, 0x022c022b, 0x022d022c, 0x022f022e, 0x02310230, 0x02330232, 0x02350234, 0x02370236, 0x02390238, 0x023a023a, 0x023c023b, 0x023e023d,
    0x0240023f, 0x02420241, 0x02440243, 0x02450244, 0x02470246, 0x02490248, 0x024b024a, 0x024c024c, 0x024e024d, 0x0250024f, 0x02520251, 0x02530253,
    0x02550254, 0x02570256, 0x02590258, 0x025a0259, 0x025c025b, 0x025e025d, 0x025f025f, 0x02610260, 0x02630262, 0x02650264, 0x02660265, 0x02680267,
    0x026a0269, 0x026b026a, 0x026d026c, 0x026f026e, 0x0270026f, 0x02720271, 0x02730273, 0x02750274, 0x02770276, 0x02780278, 0x027a0279, 0x027c027b,
    0x027d027c, 0x027f027e, 0x02800280, 0x02820281, 0x02840283, 0x02850284, 0x02870286, 0x02880287, 0x028a0289, 0x028b028b, 0x028d028c, 0x028f028e,
    0x0290028f, 0x02920291, 0x02930292, 0x02950294, 0x02960295, 0x02980297, 0x02990299, 0x029b029a, 0x029c029c, 0x029e029d, 0x029f029f, 0x02a102a0,
    0x02a202a2, 0x02a402a3, 0x02a502a5, 0x02a702a6, 0x02a802a8, 0x02aa02a9, 0x02ab02ab, 0x02ad02ac, 0x02ae02ae, 0x02b002af, 0x02b102b0, 0x02b302b2,
    0x02b402b3, 0x02b602b5, 0x02b702b6, 0x02b802b8, 0x02ba02b9, 0x02bb02bb, 0x02bd02bc, 0x02be02bd, 0x02c002bf, 0x02c102c0, 0x02c202c2, 0x02c402c3,
    0x02c502c5, 0x02c702c6, 0x02c802c7, 0x02c902c9, 0x02cb02ca, 0x02cc02cc, 0x02ce02cd, 0x02cf02ce, 0x02d002d0, 0x02d202d1, 0x02d302d3, 0x02d502d4,
    0x02d602d5, 0x02d702d7, 0x02d902d8, 0x02da02d9, 0x02db02db, 0x02dd02dc, 0x02de02dd, 0x02df02df, 0x02e102e0, 0x02e202e2, 0x02e402e3, 0x02e502e4,
    0x02e602e6, 0x02e802e7, 0x02e902e8, 0x02ea02ea, 0x02ec02eb, 0x02ed02ec, 0x02ee02ee, 0x02ef02ef, 0x02f102f0, 0x02f202f1, 0x02f302f3, 0x02f502f4,
    0x02f602f5, 0x02f702f7, 0x02f902f8, 0x02fa02f9, 0x02fb02fb, 0x02fd02fc, 0x02fe02fd, 0x02ff02fe, 0x03000300, 0x03020301, 0x03030302, 0x03040304,
    0x03050305, 0x03070306, 0x03080307, 0x03090309, 0x030b030a, 0x030c030b, 0x030d030c, 0x030e030e, 0x0310030f, 0x03110310, 0x03120311, 0x03130313,
    0x03150314, 0x03160315, 0x03170316, 0x03180318, 0x031a0319, 0x031b031a, 0x031c031b, 0x031d031d, 0x031e031e, 0x0320031f, 0x03210320, 0x03220321,
    0x03230323, 0x03250324, 0x03260325, 0x03270326, 0x03280328, 0x03290329, 0x032b032a, 0x032c032b, 0x032d032c, 0x032e032e, 0x032f032f, 0x03310330,
    0x03320331, 0x03330332, 0x03340334, 0x03350335, 0x03360336, 0x03380337, 0x03390338, 0x033a0339, 0x033b033b, 0x033c033c, 0x033e033d, 0x033f033e,
    0x0340033f, 0x03410340, 0x03420342, 0x03430343, 0x03440344, 0x03460345, 0x03470346, 0x03480347, 0x03490349, 0x034a034a, 0x034b034b, 0x034d034c,
    0x034e034d, 0x034f034e, 0x0350034f, 0x03510351, 0x03520352, 0x03530353, 0x03550354, 0x03560355, 0x03570356, 0x03580357, 0x03590358, 0x035a035a,
    0x035b035b, 0x035c035c, 0x035e035d, 0x035f035e, 0x0360035f, 0x03610360, 0x03620361, 0x03630363, 0x03640364, 0x03650365, 0x03660366, 0x03670367,
    0x03690368, 0x036a0369, 0x036b036a, 0x036c036b, 0x036d036c, 0x036e036e, 0x036f036f, 0x03700370, 0x03710371, 0x03720372, 0x03740373, 0x03750374,
    0x03760375, 0x03770376, 0x03780377, 0x03790378, 0x037a0379, 0x037b037b, 0x037c037c, 0x037d037d, 0x037e037e, 0x037f037f, 0x03800380, 0x03810381,
    0x03830382, 0x03840383, 0x03850384, 0x03860385, 0x03870386, 0x03880387, 0x03890388, 0x038a0389, 0x038b038a, 0x038c038c, 0x038d038d, 0x038e038e,
    0x038f038f, 0x03900390, 0x03910391, 0x03920392, 0x03930393, 0x03940394, 0x03950395, 0x03960396, 0x03970397, 0x03990398, 0x039a0399, 0x039b039a,
    0x039c039b, 0x039d039c, 0x039e039d, 0x039f039e, 0x03a0039f, 0x03a103a0, 0x03a203a1, 0x03a303a2, 0x03a403a3, 0x03a503a4, 0x03a603a5, 0x03a703a6,
    0x03a803a7, 0x03a903a8, 0x03aa03a9, 0x03ab03aa, 0x03ac03ab, 0x03ad03ac, 0x03ae03ad, 0x03af03ae, 0x03b003af, 0x03b103b0, 0x03b203b1, 0x03b303b2,
    0x03b403b3, 0x03b503b4, 0x03b603b5, 0x03b703b6, 0x03b803b7, 0x03b903b8, 0x03ba03b9, 0x03bb03ba, 0x03bc03bb, 0x03bd03bc, 0x03be03bd, 0x03bf03be,
    0x03c003bf, 0x03c103c0, 0x03c203c1, 0x03c303c2, 0x03c403c3, 0x03c503c4, 0x03c603c5, 0x03c703c6, 0x03c803c7, 0x03c903c8, 0x03ca03c9, 0x03ca03ca,
    0x03cb03cb, 0x03cc03cc, 0x03cd03cd, 0x03ce03ce, 0x03cf03cf, 0x03d003d0, 0x03d103d1, 0x03d203d2, 0x03d303d3, 0x03d403d4, 0x03d503d5, 0x03d603d6,
    0x03d703d6, 0x03d803d7, 0x03d903d8, 0x03da03d9, 0x03db03da, 0x03dc03db, 0x03dd03dc, 0x03de03dd, 0x03df03de, 0x03e003df, 0x03e003e0, 0x03e103e1,
    0x03e203e2, 0x03e303e3, 0x03e403e4, 0x03e503e5, 0x03e603e6, 0x03e703e7, 0x03e803e7, 0x03e903e8, 0x03ea03e9, 0x03eb03ea, 0x03ec03eb, 0x03ed03ec,
    0x03ee03ed, 0x03ee03ee, 0x03ef03ef, 0x03f003f0, 0x03f103f1, 0x03f203f2, 0x03f303f3, 0x03f403f4, 0x03f503f4, 0x03f603f5, 0x03f703f6, 0x03f803f7,
    0x03f903f8, 0x03fa03f9, 0x03fa03fa, 0x03fb03fb, 0x03fc03fc, 0x03fd03fd, 0x03fe03fe, 0x03ff03ff,
};
static const ULONG kBt2020ToP3[3][3] = { /* out r, g, b from in r, g, b; 18 bits, 1.0 = 0x8000 */
    {0x0abfa, 0x3dbe2, 0x3f824},
    {0x3f7a4, 0x089b3, 0x3fea8},
    {0x0005c, 0x3fd7e, 0x08226},
};

#define DSPP_TOP   0x1300u
#define DSPP(n)    (0x55000u + 0x2000u * (n))
#define FLUSH_DSPP ((1u << 13) | (1u << 14) | (1u << 17)) /* DSPP 0 and 1, and the control itself */

/* the color matrix of one mixer block: BT.2020 to P3 with night light on light while an HDR picture shows, night light
 * alone otherwise (off when there is none). Night light and HDR share this block */
static VOID DspPcc(volatile UCHAR *m, ULONG n, BOOLEAN pq)
{
    volatile UCHAR *pcc = m + DSPP(n) + 0x1700;
    static const USHORT zero[] = {0x4, 0x34, 0x40, 0x4C, 0x58, 0x64, 0x70, 0x7C};
    ULONG i, j, c;
    if (!pq && g_NightEnc[0] == 0x8000 && g_NightEnc[1] == 0x8000 && g_NightEnc[2] == 0x8000) {
        WRITE_REGISTER_ULONG((PULONG)pcc, 0);
        return;
    }
    for (i = 0; i < 3; ++i) { /* per output: constant, r, g, b; no higher terms */
        for (j = 0; j < 8; ++j)
            WRITE_REGISTER_ULONG((PULONG)(pcc + zero[j] + 4 * i), 0);
        for (c = 0; c < 3; ++c) {
            LONG v = (LONG)(kBt2020ToP3[i][c] << 14) >> 14; /* 18 bits, signed */
            v = pq ? (LONG)(((LONGLONG)v * g_NightLin[i]) >> 15) : (i == c ? (LONG)g_NightEnc[i] : 0);
            WRITE_REGISTER_ULONG((PULONG)(pcc + 0x10 + 0xC * c + 4 * i), (ULONG)v & 0x3FFFF);
        }
    }
    WRITE_REGISTER_ULONG((PULONG)pcc, 1);
}

/* both mixers' color blocks (the one that is not used ignores it); takes effect at the next flush */
static VOID DspHdr(volatile UCHAR *m, BOOLEAN on)
{
    ULONG j, n, c;
    if (on) {
        for (c = 0; c < 3; ++c)
            for (j = 0; j < 256; ++j) /* mask bits: which of the four blocks do not take the value */
                WRITE_REGISTER_ULONG((PULONG)(m + DSPP_TOP + 4 * c),
                                     kPqToLinear[j] | (0xCu << 28) | (j ? 0 : 1u << 25));
    }
    for (n = 0; n < 2; ++n) {
        volatile UCHAR *d = m + DSPP(n), *pcc = d + 0x1700, *gc = d + 0x17C0;
        if (!on) {
            WRITE_REGISTER_ULONG((PULONG)d, 0);
            DspPcc(m, n, FALSE); /* night light goes back on its own */
            WRITE_REGISTER_ULONG((PULONG)gc, 0);
            continue;
        }
        DspPcc(m, n, TRUE);
        for (c = 0; c < 3; ++c)
            WRITE_REGISTER_ULONG((PULONG)(gc + 0x8 + 8 * c), 0);
        for (j = 0; j < 512; ++j)
            for (c = 0; c < 3; ++c)
                WRITE_REGISTER_ULONG((PULONG)(gc + 0x4 + 8 * c), kLinearToPanel[j]);
        WRITE_REGISTER_ULONG((PULONG)(gc + 0x1C), 1);
        WRITE_REGISTER_ULONG((PULONG)d, 1);
        WRITE_REGISTER_ULONG((PULONG)gc, 3); /* on, round to 8 bits */
    }
}
