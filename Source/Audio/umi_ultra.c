/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Xiaomi Mi 10 ultrasonic proximity (Elliptic Labs module inside the sound DSP firmware).
 * The DSP plays an inaudible tone on the earpiece (AFE 0xB032, 96 kHz) and listens on the microphone (AFE 0xB039, 96
 * kHz). It only runs while the sensor driver asks for it. Both drivers meet at the callback object
 * \Callback\UmiProximity: argument 1 = 1 start, 2 stop (from qcSensors8250), 3 distance (from here, argument 2 = 0.1 mm
 * units, 500 = nothing near). Register values: recorded from Android on this phone (regmap trace); port layout: Xiaomi
 * kernel. Included by umi_mic.c. */

#define RX_MACRO_PHYS                  0x03200000ULL
#define RX_SWRM_PHYS                   0x03210000ULL
#define ELUS_TX_PORT                   0xB039u
#define ELUS_RX_PORT                   0xB032u
#define ELUS_MODULE_TX                 0x0F010201u
#define ELUS_OPCODE                    0x0FF10204u
#define SWRM_DP_BLOCK_CTRL3_BANK(n, m) (0x1138u + 0x100u * ((n) - 1u) + 0x40u * (m))

static volatile u8 *g_rx_macro, *g_rx_swrm;
static u8 g_rx_dev, g_rx_wid;
static volatile LONG g_elus_msgs;

/* called with every message of the module, from the receive path (APC level, a lock is held: only copy) */
typedef struct {
    u32 len, w[120];
} ELUS_MSG;

static ELUS_MSG g_elus_q[16];

void umi_ultra_rx(const u32 *w, u32 len)
{
    ELUS_MSG *m = &g_elus_q[(InterlockedIncrement(&g_elus_msgs) - 1) & 15];
    m->len = len < sizeof m->w ? len : (u32)sizeof m->w;
    RtlCopyMemory(m->w, w, m->len);
}

static PCALLBACK_OBJECT g_prox_cb;
static PVOID g_prox_reg;
static KEVENT g_prox_ev;
static volatile LONG g_prox_want, g_prox_dist = -1;
static BOOLEAN g_ultra_on;

/* float bits -> 0.1 mm, without using floating point registers */
static u32 f32_to_tenths(u32 f)
{
    s32 e = (s32)((f >> 23) & 255u) - 127 - 23;
    u64 m = ((u64)((f & 0x7FFFFFu) | 0x800000u)) * 10u;
    if (!f || (f >> 31))
        return 0;
    if (e >= 0)
        return e > 8 ? 100000u : (u32)(m << e);
    return e < -40 ? 0u : (u32)(m >> -e);
}

static void elus_report(u32 bits)
{
    u32 d = f32_to_tenths(bits);
    umi_log("ultra: distance %u.%u mm\n", d / 10u, d % 10u);
    InterlockedExchange(&g_prox_dist, (LONG)d);
    if (g_prox_cb)
        ExNotifyCallback(g_prox_cb, (PVOID)3, (PVOID)(ULONG_PTR)d);
}

static LONG g_elus_shown;

static void elus_show(void)
{
    while (g_elus_shown < g_elus_msgs) {
        if (g_elus_msgs - g_elus_shown > 16) {
            umi_log("ultra: %d messages skipped\n", g_elus_msgs - g_elus_shown - 16);
            g_elus_shown = g_elus_msgs - 16;
        }
        const ELUS_MSG *m = &g_elus_q[g_elus_shown & 15];
        const u32 *w = m->w;
        u32 n = m->len / 4u, last = 3;
        for (u32 i = 3; i < n; i++)
            if (w[i])
                last = i + 1u;
        umi_log("ultra: #%d t=%llu ms module %x param %u size %u len %u\n", g_elus_shown, umi_now_us() / 1000u, w[0],
                w[1], w[2] & 0xFFFFu, m->len);
#ifndef UMI_ULTRA_TEST
        if (last > 11u)
            last = 11u;
#endif
        for (u32 i = 3; i < last; i += 8)
            umi_log("ultra:    %3u: %08x %08x %08x %08x %08x %08x %08x %08x\n", i - 3u, w[i], w[i + 1], w[i + 2],
                    w[i + 3], w[i + 4], w[i + 5], w[i + 6], w[i + 7]);
        if (w[1] == 3u && w[3] && n > 9u && w[6] == 0x656E6F4Eu) /* w[3] counts the reports from 1 */
            elus_report(w[9]);
        g_elus_shown++;
    }
}

static BOOLEAN elus_set(const char *what, const s32 *msg, u32 words)
{
    u8 pkt[16 + 12 + 32];
    RtlZeroMemory(pkt, sizeof pkt);
    *(u16 *)pkt = (u16)ELUS_TX_PORT;
    *(u16 *)(pkt + 2) = (u16)(12u + words * 4u);
    *(u32 *)(pkt + 16) = ELUS_MODULE_TX;
    *(u32 *)(pkt + 20) = 2u;
    *(u32 *)(pkt + 24) = words * 4u;
    RtlCopyMemory(pkt + 28, msg, words * 4u);
    BOOLEAN ok = mic_apr_cmd(what, APR_SVC_AFE, 0, AFE_CMD_SET_PARAM2, pkt, 28u + words * 4u, 0, NULL);
    umi_log("ultra: %s ok=%u\n", what, ok ? 1u : 0u);
    return ok;
}

static BOOLEAN elus_afe(u16 port, u16 mask, u32 rate, u32 bits)
{
    u32 pkt[4 + 3 + 4];
    RtlZeroMemory(pkt, sizeof pkt);
    pkt[0] = port | ((12u + 16u) << 16);
    pkt[4] = AFE_MOD_AUDIO_DEV_IF;
    pkt[5] = AFE_PARAM_CDC_DMA_CFG;
    pkt[6] = 16u;
    pkt[7] = 1u;
    pkt[8] = rate;
    pkt[9] = bits;
    pkt[10] = 1u | ((u32)mask << 16);
    u16 st[2] = {port, 0};
    /* no extra delay: port, payload size, address (none), module, parameter, size, version, delay in us */
    u32 delay[4 + 3 + 2] = {port | ((12u + 8u) << 16), 0, 0, 0, AFE_MOD_AUDIO_DEV_IF, 0x00010243u, 8u, 1u, 0u};
    mic_apr_cmd("ultra AFE delay", APR_SVC_AFE, 0, AFE_CMD_SET_PARAM2, delay, sizeof delay, 0, NULL);
    BOOLEAN a = mic_apr_cmd("ultra AFE cfg", APR_SVC_AFE, 0, AFE_CMD_SET_PARAM2, pkt, sizeof pkt, 0, NULL);
    BOOLEAN b = a && mic_apr_cmd("ultra AFE start", APR_SVC_AFE, 0, AFE_CMD_START, st, sizeof st, 0, NULL);
    umi_log("ultra: port 0x%x cfg=%u start=%u\n", port, a ? 1u : 0u, b ? 1u : 0u);
    return b;
}

static void elus_afe_stop(u16 port)
{
    u16 st[2] = {port, 0};
    mic_apr_cmd("ultra AFE stop", APR_SVC_AFE, 0, AFE_CMD_STOP, st, sizeof st, 0, NULL);
}

static void rx_swr(u16 reg, u8 val)
{
    umi_wr32(g_rx_swrm, SWRM_CMD_FIFO_WR_CMD, swr_pack(&g_rx_wid, val, g_rx_dev, reg));
    umi_spin_us(300);
}

/* microphone side: add ADC3 to the running bus (ADC1 and ADC4 stay as the normal microphone set them) and start
 * decimator 2 at 96 kHz */
static void elus_mic_path(void)
{
    u8 d = g_wcd_dev_num;
    swr_update(d, WCD_TX_NEW_AMIC_MUX_CFG, 0x08u, 0x08u);
    swr_update(d, WCD_DIG_ANA_CLK_CTL, 0x18u, 0x18u);
    swr_update(d, WCD_DIG_ANA_TX_CLK_CTL, 0x1Fu, 0x1Fu);
    swr_update(d, WCD_ANA_TX_CH4, 0x40u, 0x40u);
    swr_update(d, WCD_ANA_TX_CH3, 0x1Fu, 0x08u);
    swr_update(d, WCD_DIG_TX_ANA_MODE_2_3, 0x0Fu, 0x03u);
    swr_update(d, WCD_DIG_DIG_CLK_CTL, 0x40u, 0x40u);
    swr_update(d, WCD_ANA_TX_CH4, 0x40u, 0x00u);

    u32 bank = (umi_rd32(g_tx_swrm, SWRM_MCP_STATUS) & 1u) ? 0u : 1u;
    static const u8 ch[2] = {0x01, 0x03}, off1[2] = {1, 0}, lane[2] = {0, 1};
    for (u32 p = 0; p < 2u; p++) {
        u16 b = (u16)(0x0120u + 0x100u * p + 0x10u * bank);
        swr_write(d, b, ch[p]);
        swr_write(d, (u16)(b + 2u), 1);
        swr_write(d, (u16)(b + 4u), off1[p]);
        swr_write(d, (u16)(b + 5u), 0);
        swr_write(d, (u16)(b + 8u), lane[p]);
        umi_wr32(g_tx_swrm, SWRM_DP_PORT_CTRL_BANK(2u + p, bank), ((u32)ch[p] << 24) | ((u32)off1[p] << 8) | 1u);
        umi_wr32(g_tx_swrm, SWRM_DP_PORT_CTRL_2_BANK(2u + p, bank), lane[p]);
        umi_wr32(g_tx_swrm, SWRM_DP_PORT_HCTRL_BANK(2u + p, bank), 0xF0u);
    }
    u8 id = 0x0Fu;
    umi_wr32(g_tx_swrm, SWRM_CMD_FIFO_WR_CMD, swr_pack(&id, 1u, 0x0Fu, (u16)(0x00E0u + 0x10u * bank)));
    umi_spin_us(400);
    umi_wr32(g_tx_swrm, SWRM_MCP_FRAME_CTRL_BANK(bank), (5u << 16) | (1u << 3) | 7u);
    id = 0x0Fu;
    umi_wr32(g_tx_swrm, SWRM_CMD_FIFO_WR_CMD, swr_pack(&id, (1u << 3) | 7u, 0x0Fu, (u16)(0x0060u + 0x10u * bank)));
    umi_sleep_ms(5);
    umi_log("ultra: mic bus bank want %u now %u irq 0x%x\n", bank, umi_rd32(g_tx_swrm, SWRM_MCP_STATUS) & 1u,
            umi_rd32(g_tx_swrm, SWRM_INTERRUPT_STATUS));

    umi_wr32(g_tx_macro, 0x114u, 1u);
    umi_wr32(g_tx_macro, 0x110u, 3u);
    umi_wr32(g_tx_macro, 0x500u, 0x05u);
    umi_wr32(g_tx_macro, 0x500u, 0x15u);
    umi_wr32(g_tx_macro, 0x500u, 0x35u);
    umi_wr32(g_tx_macro, 0x504u, 0x50u);
    umi_wr32(g_tx_macro, 0x518u, 2u);
    umi_wr32(g_tx_macro, 0x518u, 1u);
    umi_sleep_ms(6);
    umi_wr32(g_tx_macro, 0x50Cu, 0u);
}

static void elus_mic_unmute(void)
{
    umi_wr32(g_tx_macro, 0x504u, 0x10u);
    umi_wr32(g_tx_macro, 0x518u, 2u);
    umi_wr32(g_tx_macro, 0x500u, 0x25u);
    umi_wr32(g_tx_macro, 0x518u, 1u);
}

typedef struct {
    u16 reg;
    u8 mask, val;
} WCDSEQ;

static void wcd_seq(const WCDSEQ *s, u32 n)
{
    for (u32 i = 0; i < n; i++) {
        if (s[i].mask == 0xFFu)
            swr_write(g_wcd_dev_num, s[i].reg, s[i].val);
        else
            swr_update(g_wcd_dev_num, s[i].reg, s[i].mask, s[i].val);
    }
}

/* earpiece side */
static BOOLEAN elus_ear_path(void)
{
    umi_wr32(g_lpi_tlmm, 0x3000u, 1u << 2);        /* rx_swr_clk func1 */
    umi_wr32(g_lpi_tlmm, 0x4000u, (1u << 2) | 2u); /* rx_swr_data func1, bus hold */
    umi_wr32(g_lpi_tlmm, 0x5000u, (2u << 2) | 2u); /* rx_swr_data1 func2, bus hold */
    if (!g_rx_macro)
        g_rx_macro = (volatile u8 *)umi_map_io(RX_MACRO_PHYS, 0x1000u, FALSE);
    if (!g_rx_swrm)
        g_rx_swrm = (volatile u8 *)umi_map_io(RX_SWRM_PHYS, 0x2000u, FALSE);
    if (!g_rx_macro || !g_rx_swrm)
        return FALSE;
#define RX(o, v) umi_wr32(g_rx_macro, (o), (v))
    RX(0x100, 1);
    RX(0x100, 3);
    RX(0x104, 0);
    RX(0x104, 1);
    RX(0x108, 3);
    umi_spin_us(100);
    RX(0x108, 1);
    umi_sleep_ms(5);
    umi_log("ultra: rx macro mclk=0x%x swr=0x%x, master ver 0x%x\n", umi_rd32(g_rx_macro, 0x100),
            umi_rd32(g_rx_macro, 0x108), umi_rd32(g_rx_swrm, SWRM_COMP_HW_VERSION));
    if (umi_rd32(g_rx_swrm, SWRM_COMP_HW_VERSION) != 0x01050001u)
        return FALSE;

    umi_wr32(g_rx_swrm, SWRM_MCP_FRAME_CTRL_BANK(0), 1u << 3);
    umi_wr32(g_rx_swrm, SWRM_ENUMERATOR_CFG, 1u);
    umi_wr32(g_rx_swrm, SWRM_MCP_CFG, (umi_rd32(g_rx_swrm, SWRM_MCP_CFG) & ~0x003E0000u) | (0x1Fu << 17));
    umi_wr32(g_rx_swrm, SWRM_CMD_FIFO_CFG, 3u);
    umi_wr32(g_rx_swrm, SWRM_MCP_BUS_CTRL, 2u);
    umi_wr32(g_rx_swrm, SWRM_COMP_CFG, 2u);
    umi_wr32(g_rx_swrm, SWRM_INTERRUPT_CLEAR, 0xFFFFFFFFu);
    umi_wr32(g_rx_swrm, SWRM_COMP_CFG, 3u);
    umi_sleep_ms(30);
    umi_wr32(g_rx_swrm, SWRM_CMD_FIFO_CFG, umi_rd32(g_rx_swrm, SWRM_CMD_FIFO_CFG) | 0x80000000u);
    g_rx_dev = 0;
    for (u32 m = 1; m < 6u; m++) {
        u32 a = umi_rd32(g_rx_swrm, SWRM_ENUM_DEV_ID_1(m)), b = umi_rd32(g_rx_swrm, SWRM_ENUM_DEV_ID_2(m));
        if (a || b) {
            umi_log("ultra: earpiece bus device %u id %08x_%08x\n", m, b, a);
            if (!g_rx_dev)
                g_rx_dev = (u8)m;
        }
    }
    if (!g_rx_dev) {
        umi_log("ultra: nothing on the earpiece bus, status 0x%x\n", umi_rd32(g_rx_swrm, SWRM_MCP_SLV_STATUS));
        return FALSE;
    }

    /* wcd938x_init_reg(), the part for the outputs that umi_mic.c leaves out */
    static const WCDSEQ init[] = {
        {0x3132, 0xF0, 0x00}, {0x3140, 0x1F, 0x15}, {0x3141, 0x1F, 0x15}, {0x30DD, 0xC0, 0x80}, {0x30E2, 0xC0, 0xC0}};
    wcd_seq(init, ARRAYSIZE(init));

    RX(0x180, 5);
    RX(0x404, 8);
    RX(0x408, 0x65);
    RX(0x184, 3);
    RX(0x400, 0x14);
    RX(0x440, 9);
    RX(0x408, 0x67);
    RX(0x81C, 8);
    RX(0x410, 3);
    RX(0x200, 1);
    RX(0x220, 0xC0);
    RX(0x21C, 0);
    RX(0x20C, 0x39);
    RX(0x208, 0);
    RX(0x404, 0x48);
    RX(0x420, 0);

    static const WCDSEQ on1[] = {{0x3408, 0x01, 0x01}, {0x3008, 0x01, 0x01}, {0x340D, 0x40, 0},
                                 {0x340E, 0x40, 0},    {0x340F, 0x40, 0},    {0x3408, 0x02, 0x02},
                                 {0x3128, 0x10, 0x10}, {0x344E, 0x04, 0x04}, {0x3409, 0x01, 0x01}};
    static const WCDSEQ on2[] = {{0x30A4, 0xFF, 0x4A}, {0x3008, 0xFF, 0x05}, {0x30A8, 0xFF, 0x8F},
                                 {0x30AF, 0xFF, 0xB0}, {0x3099, 0xFF, 0x02}, {0x3098, 0xFF, 0x1C},
                                 {0x3138, 0xFF, 0x20}, {0x30BF, 0xFF, 0xC2}, {0x30D1, 0xFF, 0x42},
                                 {0x30A5, 0xFF, 0xEB}, {0x3008, 0xFF, 0x45}, {0x30AF, 0xFF, 0xF0}};
    static const WCDSEQ on3[] = {{0x3008, 0xFF, 0x4D}, {0x3008, 0xFF, 0xCD}};
    static const WCDSEQ on4[] = {{0x3099, 0xFF, 0x00}, {0x3098, 0xFF, 0x3A}, {0x3009, 0xFF, 0x04}};
    static const WCDSEQ on5[] = {{0x3465, 0x07, 0x03}, {0x300B, 0xFF, 0x82}, {0x300A, 0xFF, 0x80}};
    wcd_seq(on1, ARRAYSIZE(on1));
    umi_sleep_ms(6);
    wcd_seq(on2, ARRAYSIZE(on2));
    umi_sleep_ms(1);
    wcd_seq(on3, ARRAYSIZE(on3));
    umi_sleep_ms(1);
    wcd_seq(on4, ARRAYSIZE(on4));

    u32 bank = (umi_rd32(g_rx_swrm, SWRM_MCP_STATUS) & 1u) ? 0u : 1u;
    u16 b = (u16)(0x0120u + 0x10u * bank);
    /* HPH (port 1, lane 1) */
    rx_swr(b, 1);
    rx_swr((u16)(b + 2), 3);
    rx_swr((u16)(b + 4), 0);
    rx_swr((u16)(b + 5), 0);
    rx_swr(0x0103, 1);
    rx_swr((u16)(b + 8), 1);
    umi_wr32(g_rx_swrm, SWRM_DP_PORT_CTRL_BANK(1u, bank), (1u << 24) | 3u);
    umi_wr32(g_rx_swrm, SWRM_DP_PORT_CTRL_2_BANK(1u, bank), 1u);
    umi_wr32(g_rx_swrm, SWRM_DP_BLOCK_CTRL_1(1u), 1u);
    umi_wr32(g_rx_swrm, SWRM_DP_PORT_HCTRL_BANK(1u, bank), 0xF0u);
    /* class H (port 2) */
    b += 0x100u;
    rx_swr(b, 1);
    rx_swr((u16)(b + 2), 31);
    rx_swr((u16)(b + 4), 0);
    rx_swr((u16)(b + 5), 0);
    rx_swr((u16)(b + 6), 0x36);
    rx_swr(0x0203, 7);
    rx_swr((u16)(b + 7), 0);
    rx_swr((u16)(b + 8), 0);
    umi_wr32(g_rx_swrm, SWRM_DP_PORT_CTRL_BANK(2u, bank), (1u << 24) | 31u);
    umi_wr32(g_rx_swrm, SWRM_DP_PORT_CTRL_2_BANK(2u, bank), 0u);
    umi_wr32(g_rx_swrm, SWRM_DP_BLOCK_CTRL_1(2u), 7u);
    umi_wr32(g_rx_swrm, SWRM_DP_PORT_HCTRL_BANK(2u, bank), 0x63u);
    umi_wr32(g_rx_swrm, SWRM_DP_BLOCK_CTRL3_BANK(2u, bank), 0u);
    umi_wr32(g_rx_swrm, SWRM_MCP_FRAME_CTRL_BANK(bank), (5u << 16) | (1u << 3) | 7u);
    u8 id = 0x0Fu;
    umi_wr32(g_rx_swrm, SWRM_CMD_FIFO_WR_CMD, swr_pack(&id, (1u << 3) | 7u, 0x0Fu, (u16)(0x0060u + 0x10u * bank)));
    umi_sleep_ms(5);
    umi_log("ultra: earpiece bus bank want %u now %u irq 0x%x\n", bank, umi_rd32(g_rx_swrm, SWRM_MCP_STATUS) & 1u,
            umi_rd32(g_rx_swrm, SWRM_INTERRUPT_STATUS));

    wcd_seq(on5, ARRAYSIZE(on5));
    umi_sleep_ms(7);
    RX(0x400, 0x04);
    RX(0x400, 0x24);
    RX(0x418, 0x25);
#undef RX
    umi_log("ultra: earpiece amp ear=0x%x comp=0x%x supplies=0x%x\n", swr_read(g_wcd_dev_num, 0x300A),
            swr_read(g_wcd_dev_num, 0x300B), swr_read(g_wcd_dev_num, 0x3008));
    return TRUE;
}

static void elus_ear_off(void)
{
    if (!g_rx_macro || !g_wcd_dev_num)
        return;
    umi_wr32(g_rx_macro, 0x400u, 0x14u);
    umi_wr32(g_rx_macro, 0x418u, 0x05u);
    static const WCDSEQ off[] = {{0x300A, 0x80, 0}, {0x300B, 0x80, 0}, {0x3465, 0x07, 0}};
    wcd_seq(off, ARRAYSIZE(off));
    umi_sleep_ms(8);
    static const WCDSEQ off2[] = {{0x344E, 0x04, 0}, {0x3409, 0x01, 0}, {0x3008, 0xCD, 0}, {0x3408, 0x03, 0}};
    wcd_seq(off2, ARRAYSIZE(off2));
}

/* The earpiece plays the ultrasound and the other side of a phone call; each has its own port, the codec mixes them. */
static KMUTEX g_ear_lock;
static u32 g_ear_users;
static BOOLEAN g_ultra_ear;

static BOOLEAN ear_get(void)
{
    KeWaitForSingleObject(&g_ear_lock, Executive, KernelMode, FALSE, NULL);
    BOOLEAN ok = g_ear_users || elus_ear_path();
    if (ok)
        g_ear_users++;
    KeReleaseMutex(&g_ear_lock, FALSE);
    return ok;
}

static void ear_put(void)
{
    KeWaitForSingleObject(&g_ear_lock, Executive, KernelMode, FALSE, NULL);
    if (g_ear_users && !--g_ear_users)
        elus_ear_off();
    KeReleaseMutex(&g_ear_lock, FALSE);
}

BOOLEAN umi_ear_voice(BOOLEAN on)
{
    static BOOLEAN used;
    if (on == used)
        return TRUE;
    if (on) {
        umi_mic_hw();
        if (!g_wcd_dev_num || !g_lpi_tlmm || !ear_get())
            return FALSE;
        if (!elus_afe(UMI_PORT_EAR, 1u, 48000u, 16u)) {
            ear_put();
            return FALSE;
        }
    } else {
        elus_afe_stop(UMI_PORT_EAR);
        ear_put();
    }
    used = on;
    return TRUE;
}

/* attenuation in 1/8 dB; the codec takes whole dB, -84 is silence */
void umi_ear_volume(u32 attenuation)
{
    u32 db = attenuation / 8u;
    if (g_rx_macro)
        umi_wr32(g_rx_macro, 0x414u, (u32)(-(s32)(db > 84u ? 84u : db)) & 0xFFu);
}

/* Same order as Android's audio service: suspended while the ports start. */
static BOOLEAN ultra_start(void)
{
    static const s32 on[4] = {1, 0, 0, 0}, mode[3] = {5, 725, 0};
    static const s32 ramp[4] = {-1, 0, 0, 0}, suspend[3] = {32, 1, 0}, resume[3] = {32, 0, 0};
    static const u16 pseudo[2] = {0x8001, 1};
    umi_mic_hw();
    if (!g_wcd_dev_num || !g_tx_macro || !g_lpi_tlmm) {
        umi_log("ultra: codec not there\n");
        return FALSE;
    }
    /* enable has to come before the pseudo port: the firmware only creates its engine then */
    if (!elus_set("enable", on, 4) || !elus_set("mode", mode, 3) ||
        !mic_apr_cmd("ultra engine", APR_SVC_AFE, 0, 0x000100CFu, pseudo, 4, 0, NULL) ||
        !elus_set("ramp down", ramp, 4) || !elus_set("suspend", suspend, 3) ||
        !elus_afe(ELUS_TX_PORT, 4u, 96000u, 16u))
        return FALSE;
    elus_mic_path();
    g_ultra_ear = ear_get();
    BOOLEAN ok = g_ultra_ear && elus_afe(ELUS_RX_PORT, 1u, 96000u, 16u);
    umi_sleep_ms(60);
    elus_mic_unmute();
    return ok && elus_set("resume", resume, 3);
}

static void ultra_stop(void)
{
    static const s32 off[4] = {0, 0, 0, 0};
    static const u16 pseudo[2] = {0x8001, 0};
    if (!g_wcd_dev_num)
        return;
    elus_set("disable", off, 4);
    mic_apr_cmd("ultra engine off", APR_SVC_AFE, 0, 0x000100D0u, pseudo, 4, 0, NULL);
    if (g_ultra_ear)
        ear_put();
    g_ultra_ear = FALSE;
    elus_afe_stop(ELUS_RX_PORT);
    elus_afe_stop(ELUS_TX_PORT);
}

static VOID prox_cb(PVOID ctx, PVOID a1, PVOID a2)
{
    UNREFERENCED_PARAMETER(ctx);
    UNREFERENCED_PARAMETER(a2);
    if (a1 == (PVOID)1 || a1 == (PVOID)2) {
        InterlockedExchange(&g_prox_want, a1 == (PVOID)1);
        KeSetEvent(&g_prox_ev, IO_NO_INCREMENT, FALSE);
    }
}

#ifdef UMI_ULTRA_TEST
static void ultra_test_poll(void);
#endif

static void UltraThread(PVOID ctx)
{
    LARGE_INTEGER t;
    u32 idle = 0;
    UNREFERENCED_PARAMETER(ctx);
    for (;;) {
        t.QuadPart = g_ultra_on ? -100LL * 10000LL : -1000LL * 10000LL;
        KeWaitForSingleObject(&g_prox_ev, Executive, KernelMode, FALSE, &t);
        LONG want = InterlockedCompareExchange(&g_prox_want, 0, 0);
        if (want < 0)
            break;
#ifdef UMI_ULTRA_TEST
        ultra_test_poll();
#endif
        if (want && g_ultra_on && idle && g_prox_dist >= 0)
            ExNotifyCallback(g_prox_cb, (PVOID)3,
                             (PVOID)(ULONG_PTR)g_prox_dist); /* asked again while still running: last value */
        if (want && !g_ultra_on) {
            umi_log("ultra: start\n");
            g_ultra_on = TRUE;
            if (!ultra_start())
                umi_log("ultra: start FAILED\n");
        }
        if (want)
            idle = 0;
        else if (g_ultra_on && ++idle > 30u) {
            ultra_stop();
            g_ultra_on = FALSE;
            idle = 0;
            umi_log("ultra: stopped\n");
        } /* 3 s: Windows asks in short bursts */
        if (g_ultra_on) {
            umi_adsp_pump();
            elus_show();
        }
    }
    if (g_ultra_on) {
        ultra_stop();
        g_ultra_on = FALSE;
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static PETHREAD g_ultra_th;

void umi_ultra_init(void)
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    HANDLE th;
    KeInitializeEvent(&g_prox_ev, SynchronizationEvent, FALSE);
    KeInitializeMutex(&g_ear_lock, 0);
    RtlInitUnicodeString(&name, L"\\Callback\\UmiProximity");
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, NULL,
                               NULL); /* permanent: the name must survive without an open handle */
    if (!NT_SUCCESS(ExCreateCallback(&g_prox_cb, &oa, TRUE, TRUE))) {
        umi_log("ultra: no callback object\n");
        return;
    }
    g_prox_reg = ExRegisterCallback(g_prox_cb, prox_cb, NULL);
    if (NT_SUCCESS(PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, UltraThread, NULL))) {
        ObReferenceObjectByHandle(th, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&g_ultra_th, NULL);
        ZwClose(th);
    }
    ExNotifyCallback(g_prox_cb, (PVOID)4, NULL); /* "here now": a sensor driver that is already waiting asks again */
}

void umi_ultra_exit(void)
{
    if (!g_prox_cb) /* init did not run: the event is not set up either (a driver update stopped Windows here) */
        return;
    if (g_prox_reg) {
        ExUnregisterCallback(g_prox_reg);
        g_prox_reg = NULL;
    }
    InterlockedExchange(&g_prox_want, -1);
    KeSetEvent(&g_prox_ev, IO_NO_INCREMENT, FALSE);
    if (g_ultra_th) {
        KeWaitForSingleObject(g_ultra_th, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(g_ultra_th);
        g_ultra_th = NULL;
    }
    if (g_prox_cb) {
        ObDereferenceObject(g_prox_cb);
        g_prox_cb = NULL;
    }
}

#ifdef UMI_ULTRA_TEST
/* Test only: commands from C:\qchwnhaptics8250\ultra.txt, run once each time the number in its first line changes */
static u32 num(const char **s)
{
    const char *p = *s;
    u32 v = 0;
    BOOLEAN neg = FALSE;
    while (*p == ' ')
        p++;
    if (*p == '-') {
        neg = TRUE;
        p++;
    }
    if (p[0] == '0' && p[1] == 'x') {
        for (p += 2;; p++) {
            char c = *p;
            if (c >= '0' && c <= '9')
                v = v * 16 + (c - '0');
            else if (c >= 'a' && c <= 'f')
                v = v * 16 + 10 + (c - 'a');
            else
                break;
        }
    } else
        while (*p >= '0' && *p <= '9')
            v = v * 10 + (*p++ - '0');
    *s = p;
    return neg ? 0u - v : v;
}

void umi_sound_tune_off(u32 off);
static void ultra_test_poll(void)
{
    static char buf[4096];
    static u32 done;
    do {
        UNICODE_STRING path;
        OBJECT_ATTRIBUTES oa;
        HANDLE fh;
        IO_STATUS_BLOCK io;
        RtlInitUnicodeString(&path, L"\\??\\C:\\qchwnhaptics8250\\ultra.txt");
        InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        if (!NT_SUCCESS(ZwCreateFile(&fh, GENERIC_READ | SYNCHRONIZE, &oa, &io, NULL, 0,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                                     FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0)))
            return;
        RtlZeroMemory(buf, sizeof buf);
        NTSTATUS st = ZwReadFile(fh, NULL, NULL, NULL, &io, buf, sizeof buf - 1, NULL, NULL);
        ZwClose(fh);
        const char *s = buf;
        u32 n = NT_SUCCESS(st) ? num(&s) : 0;
        if (!n || n == done)
            return;
        done = n;
        umi_log("ultra: commands %u\n", n);
        while (*s) {
            while (*s && *s != '\n')
                s++;
            if (*s)
                s++;
            char c = *s;
            if (!c || c == '\r' || c == '\n')
                continue;
            s++;
            u32 a[32], k = 0;
            RtlZeroMemory(a, sizeof a);
            for (; k < 32u; k++) {
                while (*s == ' ')
                    s++;
                if (!(*s == '-' || (*s >= '0' && *s <= '9')))
                    break;
                a[k] = num(&s);
            }
            if (c == 'q') { /* any DSP command: service, port, opcode, answer opcode, words */
                UMI_APR_ANSWER an;
                RtlZeroMemory(&an, sizeof an);
                BOOLEAN ok = umi_adsp_apr((u8)a[0], (u16)a[1], 0, a[2], a + 4, k > 4u ? (k - 4u) * 4u : 0, 3000, &an);
                umi_log("dsp: %x %x -> ok=%u op=%x len=%u: %x %x %x %x %x %x %x %x\n", a[0], a[2], ok, an.opcode,
                        an.length, an.words[0], an.words[1], an.words[2], an.words[3], an.words[4], an.words[5],
                        an.words[6], an.words[7]);
            } else if (c == 'e')
                elus_set("set", (const s32 *)a, k);
            else if (c == 'c')
                umi_log("ultra: afe command %x ok=%u\n", a[0],
                        mic_apr_cmd("afe", APR_SVC_AFE, 0, a[0], a + 1, (k - 1u) * 4u, 0, NULL));
            else if (c == 'k')
                umi_sound_tune_off(a[0]);
            else if (c == 'n') {
                if (g_prox_cb)
                    ExNotifyCallback(g_prox_cb, (PVOID)3, (PVOID)(ULONG_PTR)a[0]);
            } else if (c == 'o') {
                InterlockedExchange(&g_prox_want, (LONG)a[0]);
            } else if (c == 'i') {
                umi_mic_hw();
                umi_log("ultra: codec dev %u\n", g_wcd_dev_num);
            } else if (!g_wcd_dev_num && c != 'z')
                umi_log("ultra: codec not ready\n");
            else if (c == 'a')
                elus_afe((u16)a[0], (u16)a[1], a[2], a[3]);
            else if (c == 's')
                elus_afe_stop((u16)a[0]);
            else if (c == 'm')
                elus_mic_path();
            else if (c == 'u')
                elus_mic_unmute();
            else if (c == 'x')
                umi_log("ultra: earpiece %u\n", elus_ear_path());
            else if (c == 'y')
                elus_ear_off();
            else if (c == 'z') {
                for (u32 q = 0; q < a[0]; q += 50) {
                    umi_sleep_ms(50);
                    umi_adsp_pump();
                }
                elus_show();
            } else if (c == 'w')
                swr_write(g_wcd_dev_num, (u16)a[0], (u8)a[1]);
            else if (c == 'r')
                umi_log("ultra: codec %04x = %02x\n", a[0], swr_read(g_wcd_dev_num, (u16)a[0]));
            else if (c == 't')
                umi_wr32(g_tx_macro, a[0] & 0xFFCu, a[1]);
            else if (c == 'T')
                umi_log("ultra: tx macro %03x = %x\n", a[0], umi_rd32(g_tx_macro, a[0] & 0xFFCu));
            else if (c == 'g' && g_rx_macro)
                umi_wr32(g_rx_macro, a[0] & 0xFFCu, a[1]);
            else if (c == 'G' && g_rx_macro)
                umi_log("ultra: rx macro %03x = %x\n", a[0], umi_rd32(g_rx_macro, a[0] & 0xFFCu));
        }
        elus_show();
        umi_log("ultra: commands %u done\n", n);
    } while (0);
}

#endif
