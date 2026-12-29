/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Xiaomi Mi 10 (UMI) Internal Microphone Driver:
 * LPASS Core/Audio HW Vote + TX_CORE/NPL Clocks + LPI SWR TX + WCD9380 SoundWire +
 * Bolero TX_MACRO (0x03220000) + Q6AFE TX_CODEC_DMA_TX_3 (0xB037) + Q6ADM TX + Q6ASM READ_V3
 */
#include "umi_hw.h"

#define TLMM_SOUTH_PHYS 0x0F500000ULL
#define TLMM_SOUTH_SIZE 0x00100000u
#define WCD_RST_GPIO    32u
#define GPIO_CFG(pin)   ((pin) * 0x1000u)
#define GPIO_IO(pin)    ((pin) * 0x1000u + 4u)
#define CFG_OUTPUT      (1u << 9)
#define CFG_16MA        (7u << 6)

#define LPI_TLMM_PHYS 0x033C0000ULL
#define LPI_TLMM_SIZE 0x00010000u
#define VA_MACRO_PHYS 0x03370000ULL
#define VA_MACRO_SIZE 0x00001000u
#define TX_MACRO_PHYS 0x03220000ULL
#define TX_MACRO_SIZE 0x00001000u
#define TX_SWRM_PHYS  0x03230000ULL
#define TX_SWRM_SIZE  0x00002000u

/* SWRM registers */
#define SWRM_COMP_HW_VERSION           0x0000u
#define SWRM_COMP_CFG                  0x0004u
#define SWRM_COMP_SW_RESET             0x0008u
#define SWRM_COMP_STATUS               0x0014u
#define SWRM_INTERRUPT_STATUS          0x0200u
#define SWRM_INTERRUPT_MASK            0x0204u
#define SWRM_INTERRUPT_CLEAR           0x0208u
#define SWRM_CPU_INTERRUPT_EN          0x0210u
#define SWRM_CMD_FIFO_WR_CMD           0x0300u
#define SWRM_CMD_FIFO_RD_CMD           0x0304u
#define SWRM_CMD_FIFO_STATUS           0x030Cu
#define SWRM_CMD_FIFO_CFG              0x0314u
#define SWRM_CMD_FIFO_RD_FIFO          0x0318u
#define SWRM_ENUMERATOR_CFG            0x0500u
#define SWRM_ENUM_DEV_ID_1(m)          (0x0530u + 8u * (m))
#define SWRM_ENUM_DEV_ID_2(m)          (0x0534u + 8u * (m))
#define SWRM_MCP_FRAME_CTRL_BANK(m)    (0x101Cu + 0x40u * (m))
#define SWRM_MCP_BUS_CTRL              0x1044u
#define SWRM_MCP_CFG                   0x1048u
#define SWRM_MCP_STATUS                0x104Cu
#define SWRM_MCP_SLV_STATUS            0x1090u
#define SWRM_DP_PORT_CTRL_BANK(n, m)   (0x1124u + 0x100u * ((n) - 1u) + 0x40u * (m))
#define SWRM_DP_PORT_CTRL_2_BANK(n, m) (0x1128u + 0x100u * ((n) - 1u) + 0x40u * (m))
#define SWRM_DP_BLOCK_CTRL_1(n)        (0x112Cu + 0x100u * ((n) - 1u))
#define SWRM_DP_PORT_HCTRL_BANK(n, m)  (0x1134u + 0x100u * ((n) - 1u) + 0x40u * (m))

/* Bolero TX_MACRO registers */
#define TX_MCLK_CONTROL      0x0000u
#define TX_FS_CNT_CONTROL    0x0004u
#define TX_SWR_CONTROL       0x0008u
#define TX_TOP_CSR_TOP_CFG0  0x0080u
#define TX_TOP_CSR_SWR_CTRL  0x0088u
#define TX_TOP_CSR_FREQ_MCLK 0x0090u
#define TX_ADC_MUX0_CFG0     0x0100u
#define TX_ADC_MUX0_CFG1     0x0104u
#define MIC_BOTTOM           1u /* codec ADC1, input 1 */
#define MIC_TOP              4u /* codec ADC4, input 5 (Android: speaker-mic) */
#define TX0_PATH_CTL         0x0400u
#define TX0_PATH_CFG0        0x0404u
#define TX0_VOL_CTL          0x040Cu
#define TX0_PATH_SEC2        0x0418u
#define TX0_PATH_SEC7        0x042Cu

/* WCD9380 registers (over TX SoundWire slave, WCD938X_BASE_ADDRESS = 0x3000) */
#define WCD_ANA_BIAS            0x3001u
#define WCD_ANA_TX_CH1          0x300Eu
#define WCD_ANA_TX_CH2          0x300Fu
#define WCD_ANA_TX_CH3          0x3010u
#define WCD_ANA_TX_CH4          0x3011u
#define WCD_ANA_MICB1_DSP_EN    0x3012u
#define WCD_ANA_MICB1           0x3022u
#define WCD_ANA_MICB4           0x3026u
#define WCD_BIAS_VBG_FINE_ADJ   0x3029u
#define WCD_MICB1_TEST_CTL_1    0x306Bu
#define WCD_MICB1_TEST_CTL_2    0x306Cu
#define WCD_MICB4_TEST_CTL_1    0x3074u
#define WCD_MICB4_TEST_CTL_2    0x3075u
#define WCD_TX_1_2_SAR1_ERR     0x3086u
#define WCD_TX_3_4_TEST_BLK_EN2 0x308Fu
#define WCD_SLEEP_CTL           0x3103u
#define WCD_TX_NEW_AMIC_MUX_CFG 0x3127u
#define WCD_LDORXTX_CONFIG      0x312Au
#define WCD_LDORXTX_INT_STATUS  0x3145u
#define WCD_DIG_CHIP_ID0        0x3401u
#define WCD_DIG_CHIP_ID1        0x3402u
#define WCD_DIG_CHIP_ID2        0x3403u
#define WCD_DIG_CHIP_ID3        0x3404u
#define WCD_DIG_SWR_TX_CLK_RATE 0x3405u
#define WCD_DIG_ANA_CLK_CTL     0x3408u
#define WCD_DIG_DIG_CLK_CTL     0x3409u
#define WCD_DIG_TX_ANA_MODE_0_1 0x3410u
#define WCD_DIG_TX_ANA_MODE_2_3 0x3411u
#define WCD_DIG_ANA_TX_CLK_CTL  0x3417u
#define WCD_DIG_CDC_REQ_CTL     0x3457u
#define WCD_DIG_CDC_AMIC_CTL    0x345Au
#define WCD_DIG_TX_REQ_FB_CTL_0 0x34D0u
#define WCD_DIG_TX_REQ_FB_CTL_1 0x34D1u
#define WCD_DIG_TX_REQ_FB_CTL_2 0x34D2u
#define WCD_DIG_TX_REQ_FB_CTL_3 0x34D3u
#define WCD_DIG_TX_REQ_FB_CTL_4 0x34D4u

/* APR services & opcodes */
#define APR_SVC_AFE   4u
#define APR_SVC_ASM   7u
#define APR_SVC_ADM   8u
#define APR_BASIC_RSP 0x000110E8u

#define AFE_PORT_TX_CDC_DMA_3 0xB037u
#define AFE_CMD_START         0x000100E5u
#define AFE_CMD_STOP          0x000100E6u
#define AFE_CMD_SET_PARAM2    0x000100EFu
#define AFE_SVC_SET_PARAM     0x000100F3u
#define AFE_CMD_LPASS_HW_VOTE 0x000100F4u
#define AFE_RSP_LPASS_HW_VOTE 0x000100F5u
#define AFE_MOD_AUDIO_DEV_IF  0x0001020Cu
#define AFE_PARAM_CDC_DMA_CFG 0x000102B8u
#define AFE_MOD_CLOCK         0x0001028Fu
#define AFE_PARAM_CLOCK       0x00010290u
#define CLK_TX_CORE_MCLK      0x030Cu
#define CLK_TX_CORE_NPL_MCLK  0x030Du

#define ADM_CMD_OPEN_V5  0x00010326u
#define ADM_RSP_OPEN_V5  0x00010329u
#define ADM_CMD_CLOSE_V5 0x00010327u
#define ADM_CMD_ROUTE_V5 0x00010325u

#define ASM_CMD_MAP              0x00010D92u
#define ASM_RSP_MAP              0x00010D93u
#define ASM_CMD_UNMAP            0x00010D94u
#define ASM_CMD_OPEN_RD_V3       0x00010DB4u
#define ASM_CMD_SET_ENCDEC_PARAM 0x00010C10u
#define ASM_PARAM_ENCDEC_ENC_CFG 0x00010DA3u
#define ASM_CMD_RUN_V2           0x00010DAAu
#define ASM_CMD_READ_V2          0x00010DACu
#define ASM_CMD_CLOSE            0x00010BCDu

#define AUDIO_STREAM_BITS (1ULL << 32)
#define MIC_RATE          48000u
#define MIC_PERIODS       6u
#define MIC_PERIOD_FRAMES 480u                     /* 10 ms @ 48 kHz */
#define MIC_MONO_BYTES    (MIC_PERIOD_FRAMES * 2u) /* 960 bytes mono */
#define MIC_STEREO_BYTES  (MIC_PERIOD_FRAMES * 4u) /* 1920 bytes stereo */
#define MIC_BUF_BYTES     (MIC_PERIODS * 4096u)
#define MIC_SESSION       2u
#define MIC_STREAM_PORT   ((MIC_SESSION << 8) | 1u)
#define READ_TOKEN        0x40000000u

static volatile u8 *g_lpi_tlmm, *g_tx_macro, *g_tx_swrm;
static u8 g_wcd_dev_num = 0;
static u8 g_swr_wcmd_id = 0, g_swr_rcmd_id = 0;
static BOOLEAN g_mic_hw_ready = FALSE;

static u8 *g_mic_dma_va;
static u64 g_mic_dma_dsp;
static u32 g_mic_map_hdl, g_mic_copp;
static BOOLEAN g_mic_afe_on, g_mic_mapped, g_mic_copp_open, g_mic_stream_open;
static volatile LONG g_mic_read_mask, g_mic_read_done;

static KMUTEX g_cap_lock;
static BOOLEAN g_cap_lock_init;
static PETHREAD g_cap_thread;
static volatile LONG g_cap_stop;
static u8 *g_cap_cyclic;
static u32 g_cap_cyclic_sz;
static volatile LONG64 g_cap_pos;

static BOOLEAN mic_apr_cmd(const char *what, u8 svc, u16 port, u32 op, const void *pay, u32 len, u32 wanted,
                           UMI_APR_ANSWER *out)
{
    UMI_APR_ANSWER local;
    if (!out)
        out = &local;
    if (!umi_adsp_apr(svc, port, 0, op, pay, len, 1000, out)) {
        umi_log("mic: %s (op 0x%x) TIMEOUT\n", what, op);
        return FALSE;
    }
    if (out->opcode == APR_BASIC_RSP && out->words[0] == op) {
        if (out->words[1] != 0)
            umi_log("mic: %s REFUSED err=%u\n", what, out->words[1]);
        return out->words[1] == 0 && wanted == 0;
    }
    return wanted != 0 && out->opcode == wanted;
}

static u32 swr_pack(u8 *id_ctr, u8 data, u8 dev, u16 reg)
{
    u8 id = *id_ctr;
    if (id != 0x0Fu) {
        id = (id < 14u) ? (u8)(id + 1u) : 0u;
        *id_ctr = id;
    }
    return (u32)reg | ((u32)id << 16) | ((u32)dev << 20) | ((u32)data << 24);
}

static void swr_write(u8 dev, u16 reg, u8 val)
{
    if (!g_tx_swrm || !dev)
        return;
    u32 pkt = swr_pack(&g_swr_wcmd_id, val, dev, reg);
    umi_wr32(g_tx_swrm, SWRM_CMD_FIFO_WR_CMD, pkt);
    umi_spin_us(300);
}

static u8 swr_read(u8 dev, u16 reg)
{
    if (!g_tx_swrm || !dev)
        return 0xFFu;
    u32 pkt = swr_pack(&g_swr_rcmd_id, 1u, dev, reg);
    umi_wr32(g_tx_swrm, SWRM_CMD_FIFO_RD_CMD, pkt);
    umi_spin_us(350);
    return (u8)(umi_rd32(g_tx_swrm, SWRM_CMD_FIFO_RD_FIFO) & 0xFFu);
}

static void swr_update(u8 dev, u16 reg, u8 mask, u8 val)
{
    u8 cur = swr_read(dev, reg);
    swr_write(dev, reg, (u8)((cur & ~mask) | (val & mask)));
}

static BOOLEAN mic_vote_clocks(void)
{
#pragma pack(push, 1)

    struct {
        u32 block_id;
        char name[8];
    } vote;

    struct {
        u32 mod, param;
        u16 sz, rsv;
    } hdr;

    struct {
        u32 ver, id, hz;
        u16 attr, root;
        u32 en;
    } clk;

#pragma pack(pop)
    UMI_APR_ANSWER ans;
    u8 pkt[64];

    /* 1. Vote LPASS CORE MACRO (3) and DCODEC (4) HW blocks */
    RtlZeroMemory(&vote, sizeof(vote));
    vote.block_id = 3u;
    RtlCopyMemory(vote.name, "umi_mac", 7);
    BOOLEAN v3 = mic_apr_cmd("LPASS MACRO VOTE", APR_SVC_AFE, 0, AFE_CMD_LPASS_HW_VOTE, &vote, sizeof(vote),
                             AFE_RSP_LPASS_HW_VOTE, &ans);
    umi_log("mic: LPASS MACRO vote ok=%u hdl=0x%x\n", v3 ? 1u : 0u, ans.words[0]);

    RtlZeroMemory(&vote, sizeof(vote));
    vote.block_id = 4u;
    RtlCopyMemory(vote.name, "umi_cdc", 7);
    BOOLEAN v4 = mic_apr_cmd("LPASS DCODEC VOTE", APR_SVC_AFE, 0, AFE_CMD_LPASS_HW_VOTE, &vote, sizeof(vote),
                             AFE_RSP_LPASS_HW_VOTE, &ans);
    umi_log("mic: LPASS DCODEC vote ok=%u hdl=0x%x\n", v4 ? 1u : 0u, ans.words[0]);

    /* 2. Enable TX_CORE_MCLK (0x30C) and TX_CORE_NPL_MCLK (0x30D) at 19.2 MHz */
    static const u32 clk_ids[2] = {CLK_TX_CORE_MCLK, CLK_TX_CORE_NPL_MCLK};
    for (u32 i = 0; i < 2; i++) {
        RtlZeroMemory(pkt, sizeof(pkt));
        clk.ver = 1;
        clk.id = clk_ids[i];
        clk.hz = 19200000u;
        clk.attr = 1;
        clk.root = 0;
        clk.en = 1;
        *(u32 *)pkt = (u32)(sizeof(hdr) + sizeof(clk));
        hdr.mod = AFE_MOD_CLOCK;
        hdr.param = AFE_PARAM_CLOCK;
        hdr.sz = sizeof(clk);
        hdr.rsv = 0;
        RtlCopyMemory(pkt + 16, &hdr, sizeof(hdr));
        RtlCopyMemory(pkt + 16 + sizeof(hdr), &clk, sizeof(clk));
        BOOLEAN ok =
            mic_apr_cmd("TX CLK ON", APR_SVC_AFE, 0, AFE_SVC_SET_PARAM, pkt, 16 + sizeof(hdr) + sizeof(clk), 0, NULL);
        umi_log("mic: clk 0x%x enable ok=%u\n", clk_ids[i], ok ? 1u : 0u);
    }
    return TRUE;
}

static void mic_init_hw(void)
{
    if (g_mic_hw_ready)
        return;

    mic_vote_clocks();

    /* Reset WCD9380 via TLMM_SOUTH GPIO 32 */
    volatile u8 *tlmm_s = (volatile u8 *)umi_map_io(TLMM_SOUTH_PHYS, TLMM_SOUTH_SIZE, FALSE);
    if (tlmm_s) {
        umi_wr32(tlmm_s, GPIO_CFG(WCD_RST_GPIO), CFG_OUTPUT | CFG_16MA);
        umi_wr32(tlmm_s, GPIO_IO(WCD_RST_GPIO), 0u);
        umi_sleep_ms(5);
        umi_wr32(tlmm_s, GPIO_IO(WCD_RST_GPIO), 2u);
        umi_sleep_ms(20);
        umi_unmap_io((void *)tlmm_s, TLMM_SOUTH_SIZE);
        umi_log("mic: WCD9380 GPIO 32 reset pulsed\n");
    }

    /* Configure LPI TLMM GPIOs 0, 1, 2 for TX SoundWire (func1) */
    g_lpi_tlmm = (volatile u8 *)umi_map_io(LPI_TLMM_PHYS, LPI_TLMM_SIZE, FALSE);
    if (g_lpi_tlmm) {
        umi_wr32(g_lpi_tlmm, 0x0000u, (1u << 2));      /* GPIO 0: tx_swr_clk func1 */
        umi_wr32(g_lpi_tlmm, 0x1000u, (1u << 2) | 2u); /* GPIO 1: tx_swr_data1 func1 bus-hold */
        umi_wr32(g_lpi_tlmm, 0x2000u, (1u << 2) | 2u); /* GPIO 2: tx_swr_data2 func1 bus-hold */
        umi_log("mic: LPI TLMM SWR TX pins configured\n");
    }

    /* Run Bolero qcom,fs-gen-sequence on VA_MACRO (0x03370000): 0x00|=1, 0x04|=1, 0x80|=2! */
    volatile u8 *va_macro = (volatile u8 *)umi_map_io(VA_MACRO_PHYS, VA_MACRO_SIZE, FALSE);
    if (va_macro) {
        umi_wr32(va_macro, 0x0000u, umi_rd32(va_macro, 0x0000u) | 0x01u);
        umi_wr32(va_macro, 0x0004u, umi_rd32(va_macro, 0x0004u) | 0x01u);
        umi_wr32(va_macro, 0x0080u, umi_rd32(va_macro, 0x0080u) | 0x02u);
        umi_log("mic: VA_MACRO fs-gen (0x00=0x%x 0x04=0x%x 0x80=0x%x)\n", umi_rd32(va_macro, 0x0000u),
                umi_rd32(va_macro, 0x0004u), umi_rd32(va_macro, 0x0080u));
        umi_unmap_io((void *)va_macro, VA_MACRO_SIZE);
    }

    /* Map TX_MACRO and enable MCLK + FS + SWR clocks (exact tx-macro.c sequence) */
    g_tx_macro = (volatile u8 *)umi_map_io(TX_MACRO_PHYS, TX_MACRO_SIZE, FALSE);
    if (g_tx_macro) {
        umi_wr32(g_tx_macro, TX_TOP_CSR_FREQ_MCLK, 0x01u); /* tx-macro.c:2578 ALWAYS sets bit 0 = 1! */
        umi_wr32(g_tx_macro, TX_MCLK_CONTROL, 0x01u);
        umi_wr32(g_tx_macro, TX_FS_CNT_CONTROL, 0x01u);
        umi_wr32(g_tx_macro, TX_TOP_CSR_TOP_CFG0, 0x00u); /* default 0x00 (fs-gen-sequence is VA_MACRO!) */
        umi_wr32(g_tx_macro, TX_SWR_CONTROL, 0x03u);      /* reset SWR + enable clk */
        umi_spin_us(100);
        umi_wr32(g_tx_macro, TX_SWR_CONTROL, 0x01u);      /* release SWR reset, keep clk ON */
        umi_wr32(g_tx_macro, TX_TOP_CSR_SWR_CTRL, 0x0Au); /* tx-macro.c:3066 sets 0x0A! */
        umi_wr32(g_tx_macro, TX0_PATH_SEC7, 0x0Au);       /* tx_macro_reg_init[] sets 0x0A! */
        umi_sleep_ms(5);
        umi_log("mic: TX_MACRO enabled (mclk=0x%x freq=0x%x swr=0x%x)\n", umi_rd32(g_tx_macro, TX_MCLK_CONTROL),
                umi_rd32(g_tx_macro, TX_TOP_CSR_FREQ_MCLK), umi_rd32(g_tx_macro, TX_TOP_CSR_SWR_CTRL));
    }

    /* Map TX_SWR_MASTER and initialize SoundWire bus */
    g_tx_swrm = (volatile u8 *)umi_map_io(TX_SWRM_PHYS, TX_SWRM_SIZE, FALSE);
    if (g_tx_swrm) {
        u32 ver = umi_rd32(g_tx_swrm, SWRM_COMP_HW_VERSION);
        umi_log("mic: TX_SWRM hw_ver=0x%x\n", ver);
        if (ver != 0 && ver != 0xFFFFFFFFu) {
            /* swrm_master_init sequence (Row=50 -> 1, Col=2 -> 0, SSP=1) */
            umi_wr32(g_tx_swrm, SWRM_MCP_FRAME_CTRL_BANK(0), (1u << 3) | 0u);
            umi_wr32(g_tx_swrm, SWRM_ENUMERATOR_CFG, 1u);
            u32 cfg = umi_rd32(g_tx_swrm, SWRM_MCP_CFG);
            cfg = (cfg & ~0x003E0000u) | (0x1Fu << 17);
            umi_wr32(g_tx_swrm, SWRM_MCP_CFG, cfg);
            umi_wr32(g_tx_swrm, SWRM_CMD_FIFO_CFG, 3u);
            umi_wr32(g_tx_swrm, SWRM_MCP_BUS_CTRL, 2u);
            umi_wr32(g_tx_swrm, SWRM_COMP_CFG, 2u);
            umi_wr32(g_tx_swrm, SWRM_INTERRUPT_CLEAR, 0xFFFFFFFFu);
            umi_wr32(g_tx_swrm, SWRM_INTERRUPT_MASK, 0x1FDFDu);
            umi_wr32(g_tx_swrm, SWRM_CPU_INTERRUPT_EN, 0x1FDFDu);
            umi_wr32(g_tx_swrm, SWRM_COMP_CFG, 3u);
            umi_sleep_ms(30);
            /* SWRM v1.5.1 (0x1050001): continue execute on command ignore (swr-mstr-ctrl.c:2532) */
            umi_wr32(g_tx_swrm, SWRM_CMD_FIFO_CFG, umi_rd32(g_tx_swrm, SWRM_CMD_FIFO_CFG) | 0x80000000u);

            u32 st = umi_rd32(g_tx_swrm, SWRM_COMP_STATUS);
            u32 slv = umi_rd32(g_tx_swrm, SWRM_MCP_SLV_STATUS);
            umi_log("mic: TX_SWRM comp_st=0x%x slv_st=0x%x\n", st, slv);

            for (u32 m = 1; m < 6u; m++) {
                u32 id1 = umi_rd32(g_tx_swrm, SWRM_ENUM_DEV_ID_1(m));
                u32 id2 = umi_rd32(g_tx_swrm, SWRM_ENUM_DEV_ID_2(m));
                if (id1 || id2) {
                    umi_log("mic: SWR slave[%u] dev_id=0x%08x_%08x\n", m, id2, id1);
                    if (!g_wcd_dev_num)
                        g_wcd_dev_num = (u8)m;
                }
            }
            if (g_wcd_dev_num) {
                u8 c0 = swr_read(g_wcd_dev_num, WCD_DIG_CHIP_ID0);
                u8 c1 = swr_read(g_wcd_dev_num, WCD_DIG_CHIP_ID1);
                u8 c2 = swr_read(g_wcd_dev_num, WCD_DIG_CHIP_ID2);
                u8 c3 = swr_read(g_wcd_dev_num, WCD_DIG_CHIP_ID3);
                umi_log("mic: WCD9380 dev=%u chip_id=%02x %02x %02x %02x\n", g_wcd_dev_num, c0, c1, c2, c3);

                /* Exact wcd938x_init_reg() from wcd938x.c:220-275: wake from SLEEP_CTL + enable LDORXTX + ANA_BIAS! */
                swr_update(g_wcd_dev_num, WCD_SLEEP_CTL, 0x0Eu, 0x0Eu);
                swr_update(g_wcd_dev_num, WCD_SLEEP_CTL, 0x80u, 0x80u);
                umi_sleep_ms(2);
                swr_update(g_wcd_dev_num, WCD_SLEEP_CTL, 0x40u, 0x40u);
                umi_sleep_ms(2);
                swr_update(g_wcd_dev_num, WCD_LDORXTX_CONFIG, 0x10u, 0x00u); /* Enable internal RX/TX LDO! */
                swr_update(g_wcd_dev_num, WCD_BIAS_VBG_FINE_ADJ, 0xF0u, 0x80u);
                swr_update(g_wcd_dev_num, WCD_ANA_BIAS, 0x80u, 0x80u); /* Master bandgap ON */
                swr_update(g_wcd_dev_num, WCD_ANA_BIAS, 0x40u, 0x40u); /* Precharge ON */
                umi_sleep_ms(12);
                swr_update(g_wcd_dev_num, WCD_ANA_BIAS, 0x40u, 0x00u); /* Release precharge */
                swr_write(g_wcd_dev_num, WCD_DIG_TX_REQ_FB_CTL_0, 0x55u);
                swr_write(g_wcd_dev_num, WCD_DIG_TX_REQ_FB_CTL_1, 0x44u);
                swr_write(g_wcd_dev_num, WCD_DIG_TX_REQ_FB_CTL_2, 0x11u);
                swr_write(g_wcd_dev_num, WCD_DIG_TX_REQ_FB_CTL_3, 0x00u);
                swr_write(g_wcd_dev_num, WCD_DIG_TX_REQ_FB_CTL_4, 0x00u);
                swr_update(g_wcd_dev_num, WCD_MICB1_TEST_CTL_1, 0xE0u, 0xE0u);
                swr_update(g_wcd_dev_num, WCD_MICB4_TEST_CTL_1, 0xE0u, 0xE0u);
                swr_update(g_wcd_dev_num, WCD_TX_3_4_TEST_BLK_EN2, 0x01u, 0x00u);

                /* MICBIAS1 + MICBIAS4 + AMIC1->ADC1 & INP5->ADC4 power-up from wcd938x.c */
                swr_write(g_wcd_dev_num, WCD_DIG_SWR_TX_CLK_RATE, 0x11u);     /* 4.8 MHz both banks */
                swr_update(g_wcd_dev_num, WCD_DIG_ANA_CLK_CTL, 0x18u, 0x18u); /* Enable ANA MCLK + TX */
                swr_update(g_wcd_dev_num, WCD_DIG_ANA_TX_CLK_CTL, 0x01u, 0x01u);
                swr_update(g_wcd_dev_num, WCD_MICB1_TEST_CTL_2, 0x01u, 0x01u);
                swr_update(g_wcd_dev_num, WCD_MICB4_TEST_CTL_2, 0x01u, 0x01u);
                swr_update(g_wcd_dev_num, WCD_ANA_MICB1, 0x3Fu, 0x10u); /* 1.8V VOUT */
                swr_update(g_wcd_dev_num, WCD_ANA_MICB1, 0xC0u, 0x40u); /* Enable MICBIAS1 */
                swr_update(g_wcd_dev_num, WCD_ANA_MICB4, 0x3Fu, 0x10u); /* 1.8V VOUT */
                swr_update(g_wcd_dev_num, WCD_ANA_MICB4, 0xC0u, 0x40u); /* Enable MICBIAS4 */
                umi_sleep_ms(2);
                swr_update(g_wcd_dev_num, WCD_TX_NEW_AMIC_MUX_CFG, 0x20u, 0x00u); /* ADC4 MUX = INP5 */
                swr_update(g_wcd_dev_num, WCD_DIG_CDC_AMIC_CTL, 0x0Fu, 0x0Fu);    /* Select AMIC (not DMIC) */
                swr_update(g_wcd_dev_num, WCD_DIG_CDC_REQ_CTL, 0x03u, 0x02u);     /* ADC REQ enable */
                /* Enable ADC1 (ch0) */
                swr_update(g_wcd_dev_num, WCD_ANA_TX_CH2, 0x40u, 0x40u); /* TX ch0 hold=1 */
                swr_update(g_wcd_dev_num, WCD_ANA_TX_CH1, 0x1Fu, 0x06u); /* ADC1 Volume=6 (Android mixer_paths) */
                swr_update(g_wcd_dev_num, WCD_DIG_TX_ANA_MODE_0_1, 0x0Fu, 0x03u); /* NORMAL */
                swr_update(g_wcd_dev_num, WCD_DIG_DIG_CLK_CTL, 0x10u, 0x10u);     /* ADC1 dig clk */
                swr_update(g_wcd_dev_num, WCD_ANA_TX_CH2, 0x40u, 0x00u);          /* Release ch0 hold */
                /* Enable ADC4 (ch3 = INP5 speaker-mic) */
                swr_update(g_wcd_dev_num, WCD_ANA_TX_CH4, 0x20u, 0x20u); /* TX ch3 hold=1 */
                swr_update(g_wcd_dev_num, WCD_ANA_TX_CH4, 0x1Fu, 0x06u); /* ADC4 Volume=6 (Android mixer_paths) */
                swr_update(g_wcd_dev_num, WCD_DIG_TX_ANA_MODE_2_3, 0xF0u, 0x30u); /* NORMAL */
                swr_update(g_wcd_dev_num, WCD_DIG_DIG_CLK_CTL, 0x80u, 0x80u);     /* ADC4 dig clk */
                swr_update(g_wcd_dev_num, WCD_ANA_TX_CH4, 0x20u, 0x00u);          /* Release ch3 hold */

                /* Exact kona-port-config.h tx_frame_params_default:
                 *   [1] Master Port 2 / Slave Port 0 (ADC1): { si=1, off1=1, off2=0, lane=0 }
                 *   [2] Master Port 3 / Slave Port 1 (ADC4): { si=1, off1=0, off2=0, lane=1 }
                 */
                u32 b_before = umi_rd32(g_tx_swrm, SWRM_MCP_STATUS) & 1u;
                u32 bank = b_before ? 0u : 1u;
                u16 base = (u16)(0x0120u + 0x10u * bank);
                u16 base1 = (u16)(0x0220u + 0x10u * bank);

                /* Slave Port 0 (DP1 = WCD9380 ADC1, ch 0) */
                swr_write(g_wcd_dev_num, (u16)(base + 0u), 0x01u);
                swr_write(g_wcd_dev_num, (u16)(base + 2u), 0x01u);
                swr_write(g_wcd_dev_num, (u16)(base + 4u), 0x01u);
                swr_write(g_wcd_dev_num, (u16)(base + 5u), 0x00u);
                swr_write(g_wcd_dev_num, (u16)(base + 8u), 0x00u);

                /* Slave Port 1 (DP2 = WCD9380 ADC4, ch 1 = mask 0x02) */
                swr_write(g_wcd_dev_num, (u16)(base1 + 0u), 0x02u);
                swr_write(g_wcd_dev_num, (u16)(base1 + 2u), 0x01u);
                swr_write(g_wcd_dev_num, (u16)(base1 + 4u), 0x00u);
                swr_write(g_wcd_dev_num, (u16)(base1 + 5u), 0x00u);
                swr_write(g_wcd_dev_num, (u16)(base1 + 8u), 0x01u);

                /* Master Port 2 (ADC1) & Master Port 3 (ADC4) */
                umi_wr32(g_tx_swrm, SWRM_DP_PORT_CTRL_BANK(2, bank), (0x01u << 24) | (0x01u << 8) | 0x01u);
                umi_wr32(g_tx_swrm, SWRM_DP_PORT_CTRL_2_BANK(2, bank), 0x00u);
                umi_wr32(g_tx_swrm, SWRM_DP_PORT_HCTRL_BANK(2, bank), 0xF0u);

                umi_wr32(g_tx_swrm, SWRM_DP_PORT_CTRL_BANK(3, bank), (0x02u << 24) | (0x00u << 8) | 0x01u);
                umi_wr32(g_tx_swrm, SWRM_DP_PORT_CTRL_2_BANK(3, bank), 0x01u);
                umi_wr32(g_tx_swrm, SWRM_DP_PORT_HCTRL_BANK(3, bank), 0xF0u);

                /* Broadcast HOST_CLK_DIV2_CTL (0xE0+0x10*bank) = 1 (swr-mstr-ctrl.c:1436) */
                u8 bcast_div = 0x00u;
                umi_wr32(g_tx_swrm, SWRM_CMD_FIFO_WR_CMD,
                         swr_pack(&bcast_div, 0x01u, 0x0Fu, (u16)(0x00E0u + 0x10u * bank)));
                umi_spin_us(400);

                /* 2 ADCs @ 4.8 MHz = 9.6 MHz agg_clk -> bus_clk=9.6MHz (clk_div=0),
                 * ssp_period = (9.6e6 * 2) / (50 * 16 * 4000) = 6 -> (6-1)<<16 = 5<<16!
                 * Set WCD_DIG_SWR_TX_CLK_RATE = 0x00 (9.6 MHz) to match! */
                swr_write(g_wcd_dev_num, WCD_DIG_SWR_TX_CLK_RATE, 0x00u);
                u32 fctrl = (5u << 16) | (0u << 8) | (1u << 3) | 7u;
                umi_wr32(g_tx_swrm, SWRM_MCP_FRAME_CTRL_BANK(bank), fctrl);
                umi_wr32(g_tx_swrm, SWRM_INTERRUPT_CLEAR, 0xFFFFFFFFu);
                u8 bcast_id = 0x0Fu;
                umi_wr32(g_tx_swrm, SWRM_CMD_FIFO_WR_CMD,
                         swr_pack(&bcast_id, (1u << 3) | 7u, 0x0Fu, (u16)(0x0060u + 0x10u * bank)));
                umi_sleep_ms(15);
                u32 b_after = umi_rd32(g_tx_swrm, SWRM_MCP_STATUS) & 1u;
                umi_log(
                    "mic: SWR PDM bank %u->%u fctrl=0x%x irq=0x%x ldo_st=0x%x req=0x%x ch2=0x%x ch4=0x%x sar1=0x%x\n",
                    b_before, b_after, umi_rd32(g_tx_swrm, SWRM_MCP_FRAME_CTRL_BANK(bank)),
                    umi_rd32(g_tx_swrm, SWRM_INTERRUPT_STATUS), swr_read(g_wcd_dev_num, WCD_LDORXTX_INT_STATUS),
                    swr_read(g_wcd_dev_num, WCD_DIG_CDC_REQ_CTL), swr_read(g_wcd_dev_num, WCD_ANA_TX_CH2),
                    swr_read(g_wcd_dev_num, WCD_ANA_TX_CH4), swr_read(g_wcd_dev_num, WCD_TX_1_2_SAR1_ERR));
            }
        }
    }

    /* Configure TX_MACRO DEC0 -> TX_CDC_DMA_TX_3 (SWR_MIC, UNMUTED!) */
    if (g_tx_macro) {
        umi_wr32(g_tx_macro, TX_ADC_MUX0_CFG1, 0x01u); /* SWR_MIC */
        umi_wr32(g_tx_macro, TX_ADC_MUX0_CFG0, MIC_TOP);
        umi_wr32(g_tx_macro, TX0_PATH_CFG0, 0x50u);    /* CF_MIN_3DB_150HZ (2<<5) | HPF_EN (0x10) */
        umi_wr32(g_tx_macro, TX0_VOL_CTL, 0x00u);      /* 0 dB (TX_DEC0 Volume=84) */
        umi_wr32(g_tx_macro, TX0_PATH_CTL, 0x34u);     /* CLK EN (bit 5), MUTE (bit 4=1), 48kHz (4) */
        if (g_wcd_dev_num) {
            swr_write(g_wcd_dev_num, WCD_ANA_TX_CH2, 0x00u); /* bolero_clear_amic_tx_hold AFTER SWR+DEC0 on */
        }
        umi_wr32(g_tx_macro, TX0_PATH_SEC2, 0x02u); /* HPF gate toggle */
        umi_sleep_ms(5);
        umi_wr32(g_tx_macro, TX0_PATH_SEC2, 0x01u); /* HPF release */
        umi_sleep_ms(10);
        umi_wr32(g_tx_macro, TX0_PATH_CTL, 0x24u); /* UNMUTE (bit 4=0) */
    }

    g_mic_hw_ready = TRUE;
}

static volatile u32 g_mic_rd_off[MIC_PERIODS] = {0};
static volatile u32 g_mic_last_op = 0, g_mic_last_len = 0, g_mic_last_st = 0, g_mic_last_sz = 0, g_mic_last_off = 0;

void umi_mic_on_read_done(u32 tok, u32 op, const u32 *pay, u32 len)
{
    if (tok & READ_TOKEN) {
        u32 p = tok & 31u;
        u32 w0 = (pay && len >= 4u) ? pay[0] : 0u;
        u32 w4 = (pay && len >= 20u) ? pay[4] : 0u;
        u32 w5 = (pay && len >= 24u) ? pay[5] : 0u;
        if (p < MIC_PERIODS && op == 0x00010DADu && w5 < 512u) {
            g_mic_rd_off[p] = w5;
        }
        g_mic_last_op = op;
        g_mic_last_len = len;
        g_mic_last_st = w0;
        g_mic_last_sz = w4;
        g_mic_last_off = w5;
        InterlockedIncrement(&g_mic_read_done);
        InterlockedOr(&g_mic_read_mask, (LONG)(1u << p));
    }
}

static KMUTEX g_hw_lock;
static u32 g_afe_users; /* Windows' recording and a phone call share the port */

/* Configure & start AFE TX_CODEC_DMA_TX_3 (0xB037) */
static BOOLEAN mic_afe_start(void)
{
#pragma pack(push, 1)

    struct {
        u32 mod, param;
        u16 sz, rsv;
    } hdr;

    struct {
        u32 ver, rate;
        u16 bits, fmt, ch, mask;
    } dma = {1, MIC_RATE, 16, 0, 1, 1};

#pragma pack(pop)
    u8 pkt[64];
    RtlZeroMemory(pkt, sizeof(pkt));
    *(u16 *)pkt = AFE_PORT_TX_CDC_DMA_3;
    *(u16 *)(pkt + 2) = (u16)(sizeof(hdr) + sizeof(dma));
    hdr.mod = AFE_MOD_AUDIO_DEV_IF;
    hdr.param = AFE_PARAM_CDC_DMA_CFG;
    hdr.sz = sizeof(dma);
    hdr.rsv = 0;
    RtlCopyMemory(pkt + 16, &hdr, sizeof(hdr));
    RtlCopyMemory(pkt + 16 + sizeof(hdr), &dma, sizeof(dma));
    if (!mic_apr_cmd("AFE TX_CDC_DMA cfg", APR_SVC_AFE, 0, AFE_CMD_SET_PARAM2, pkt, 16 + sizeof(hdr) + sizeof(dma), 0,
                     NULL))
        return FALSE;

    u16 st[2] = {AFE_PORT_TX_CDC_DMA_3, 0};
    if (!mic_apr_cmd("AFE TX_CDC_DMA START", APR_SVC_AFE, 0, AFE_CMD_START, st, sizeof(st), 0, NULL))
        return FALSE;
    return TRUE;
}

static void mic_afe_stop(void)
{
    u16 st[2] = {AFE_PORT_TX_CDC_DMA_3, 0};
    mic_apr_cmd("AFE TX STOP", APR_SVC_AFE, 0, AFE_CMD_STOP, st, sizeof(st), 0, NULL);
}

static BOOLEAN mic_afe_get(void)
{
    KeWaitForSingleObject(&g_hw_lock, Executive, KernelMode, FALSE, NULL);
    BOOLEAN ok = g_afe_users || mic_afe_start();
    if (ok)
        g_afe_users++;
    KeReleaseMutex(&g_hw_lock, FALSE);
    return ok;
}

static void mic_afe_put(void)
{
    KeWaitForSingleObject(&g_hw_lock, Executive, KernelMode, FALSE, NULL);
    if (g_afe_users && !--g_afe_users) {
        mic_afe_stop();
    }
    KeReleaseMutex(&g_hw_lock, FALSE);
}

static BOOLEAN mic_stream_open_hw(void)
{
#pragma pack(push, 1)

    struct {
        u32 mod, param;
        u16 sz, rsv;
    } hdr;

    struct {
        u16 pool, regions;
        u32 prop;
        u32 lo, hi, sz;
    } map;

    struct {
        u16 flags, mode, ep1, ep2;
        u32 topo;
        u16 ch, bits;
        u32 rate;
        u8 chmap[8];
    } adm_open = {0, 2, AFE_PORT_TX_CDC_DMA_3, 0xFFFF, 0x00010314u, 1, 16, MIC_RATE, {4, 0, 0, 0, 0, 0, 0, 0}};

    struct {
        u32 mat, sess;
        u16 sid, copps;
        u16 copp[2];
    } route = {1, 1, MIC_SESSION, 1, {0, 0}};

    struct {
        u32 mode, src, preproc, enc;
        u16 bits, rsv;
    } rd_open = {0, 0, 0x00010C68u, 0x00010DA5u, 16, 0};

    struct {
        u32 param_id, param_sz, frames_per_buf, blk_sz;
        u16 ch, bits;
        u32 rate;
        u16 is_sig, rsv;
        u8 chmap[8];
    } enc_cfg = {ASM_PARAM_ENCDEC_ENC_CFG, 28, 1, 20, 1, 16, MIC_RATE, 1, 0, {4, 0, 0, 0, 0, 0, 0, 0}};

#pragma pack(pop)
    u8 pkt[64];
    u32 run[3] = {0, 0, 0};
    UMI_APR_ANSWER ans;

    if (!mic_afe_get())
        return FALSE;
    g_mic_afe_on = TRUE;

    /* 2. Allocate & map DMA ring */
    PHYSICAL_ADDRESS low = {0}, high, bound = {0};
    high.QuadPart = 0xFFFFFFFFLL;
    g_mic_dma_va = (u8 *)MmAllocateContiguousMemorySpecifyCache(MIC_BUF_BYTES, low, high, bound, MmNonCached);
    if (!g_mic_dma_va)
        return FALSE;
    RtlZeroMemory(g_mic_dma_va, MIC_BUF_BYTES);
    PHYSICAL_ADDRESS pa = MmGetPhysicalAddress(g_mic_dma_va);
    g_mic_dma_dsp = (u64)pa.QuadPart | AUDIO_STREAM_BITS;

    map.pool = 3;
    map.regions = 1;
    map.prop = 0;
    map.lo = (u32)g_mic_dma_dsp;
    map.hi = (u32)(g_mic_dma_dsp >> 32);
    map.sz = MIC_BUF_BYTES;
    if (!mic_apr_cmd("ASM TX MAP", APR_SVC_ASM, 0, ASM_CMD_MAP, &map, sizeof(map), ASM_RSP_MAP, &ans))
        return FALSE;
    g_mic_mapped = TRUE;
    g_mic_map_hdl = ans.words[0];

    /* 3. Open ADM TX COPP, ASM READ_V3, Route, EncCfg, Run */
    if (!mic_apr_cmd("ADM TX OPEN", APR_SVC_ADM, AFE_PORT_TX_CDC_DMA_3, ADM_CMD_OPEN_V5, &adm_open, sizeof(adm_open),
                     ADM_RSP_OPEN_V5, &ans) ||
        ans.words[0] != 0)
        return FALSE;
    g_mic_copp_open = TRUE;
    g_mic_copp = ans.words[1] & 0xFFFFu;
    route.copp[0] = (u16)g_mic_copp;

    if (!mic_apr_cmd("ASM OPEN_RD_V3", APR_SVC_ASM, MIC_STREAM_PORT, ASM_CMD_OPEN_RD_V3, &rd_open, sizeof(rd_open), 0,
                     NULL))
        return FALSE;
    g_mic_stream_open = TRUE;

    return mic_apr_cmd("ADM TX ROUTE", APR_SVC_ADM, 0, ADM_CMD_ROUTE_V5, &route, sizeof(route), 0, NULL) &&
           mic_apr_cmd("ASM ENC_CFG", APR_SVC_ASM, MIC_STREAM_PORT, ASM_CMD_SET_ENCDEC_PARAM, &enc_cfg, sizeof(enc_cfg),
                       0, NULL) &&
           mic_apr_cmd("ASM TX RUN", APR_SVC_ASM, MIC_STREAM_PORT, ASM_CMD_RUN_V2, run, sizeof(run), 0, NULL);
}

static void mic_stream_close_hw(void)
{
    if (g_mic_stream_open) {
        mic_apr_cmd("ASM TX CLOSE", APR_SVC_ASM, MIC_STREAM_PORT, ASM_CMD_CLOSE, NULL, 0, 0, NULL);
        g_mic_stream_open = FALSE;
    }
    if (g_mic_copp_open) {
        mic_apr_cmd("ADM TX CLOSE", APR_SVC_ADM, (u16)g_mic_copp, ADM_CMD_CLOSE_V5, NULL, 0, 0, NULL);
        g_mic_copp_open = FALSE;
    }
    if (g_mic_mapped) {
        mic_apr_cmd("ASM TX UNMAP", APR_SVC_ASM, 0, ASM_CMD_UNMAP, &g_mic_map_hdl, 4, 0, NULL);
        g_mic_mapped = FALSE;
    }
    if (g_mic_dma_va) {
        MmFreeContiguousMemory(g_mic_dma_va);
        g_mic_dma_va = NULL;
    }
    if (g_mic_afe_on) {
        mic_afe_put();
        g_mic_afe_on = FALSE;
    }
}

static void submit_read_period(u32 p)
{
    u32 rd[5] = {(u32)(g_mic_dma_dsp + 4096u * p), (u32)((g_mic_dma_dsp + 4096u * p) >> 32), g_mic_map_hdl,
                 MIC_MONO_BYTES, p};
    umi_adsp_apr(APR_SVC_ASM, MIC_STREAM_PORT, READ_TOKEN | p, ASM_CMD_READ_V2, rd, sizeof(rd), 0, NULL);
}

void umi_mic_hw(void)
{
    KeWaitForSingleObject(&g_hw_lock, Executive, KernelMode, FALSE, NULL);
    mic_init_hw();
    KeReleaseMutex(&g_hw_lock, FALSE);
}

/* Only the call thread calls this. */
/* Like Android: bottom microphone with the earpiece, top microphone for everything else. */
void umi_mic_bottom(BOOLEAN on)
{
    if (g_mic_hw_ready && g_tx_macro)
        umi_wr32(g_tx_macro, TX_ADC_MUX0_CFG0, on ? MIC_BOTTOM : MIC_TOP);
}

BOOLEAN umi_mic_voice(BOOLEAN on)
{
    static BOOLEAN used;
    if (on == used)
        return TRUE;
    if (on) {
        umi_mic_hw();
        used = mic_afe_get();
        return used;
    }
    used = FALSE;
    mic_afe_put();
    return TRUE;
}

static void CaptureThread(PVOID ctx)
{
    UNREFERENCED_PARAMETER(ctx);
    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);

    umi_mic_hw();
    if (!mic_stream_open_hw()) {
        umi_log("mic: mic_stream_open_hw FAILED\n");
        mic_stream_close_hw();
        PsTerminateSystemThread(STATUS_UNSUCCESSFUL);
        return;
    }
    umi_log("mic: capture stream active (48kHz)\n");

    InterlockedExchange(&g_mic_read_mask, 0);
    InterlockedExchange(&g_mic_read_done, 0);
    u32 write_off = 0;
    u32 log_frames = 0;

    for (u32 p = 0; p < MIC_PERIODS; p++)
        submit_read_period(p);
    /* The DSP returns the blocks in the order they were queued. Take them in that order too: going 0..5 swapped blocks
     * 5 and 0 whenever both came back in one pass (the 2 ms sleep can last 15.6 ms), heard as crackling. */
    LONG pending = 0;
    u32 next_p = 0, stuck = 0;

    while (!InterlockedCompareExchange(&g_cap_stop, 0, 0)) {
        umi_adsp_pump();
        pending |= InterlockedExchange(&g_mic_read_mask, 0);
        if (pending && !(pending & (1 << next_p)) &&
            ++stuck > 30u) { /* a block got lost: go on with the oldest one that is there */
            while (!(pending & (1 << next_p)))
                next_p = (next_p + 1u) % MIC_PERIODS;
            umi_log("mic: block lost, continuing at %u\n", next_p);
        }
        if (pending & (1 << next_p)) {
            stuck = 0;
            while (pending & (1 << next_p)) {
                u32 p = next_p;
                pending &= ~(1 << p);
                next_p = (p + 1u) % MIC_PERIODS;
                const s16 *src = (const s16 *)(g_mic_dma_va + 4096u * p + g_mic_rd_off[p]);
                s32 peak = 0;
                if (g_cap_cyclic && g_cap_cyclic_sz >= 4u) {
                    /* Expand 480 mono frames -> 480 stereo frames (1920 bytes) into WaveRT cyclic buffer */
                    for (u32 i = 0; i < MIC_PERIOD_FRAMES; i++) {
                        s16 s = src[i];
                        s32 a = (s < 0) ? -s : s;
                        if (a > peak)
                            peak = a;
                        s16 *dst = (s16 *)(g_cap_cyclic + write_off);
                        dst[0] = s;
                        dst[1] = s;
                        write_off += 4u;
                        if (write_off >= g_cap_cyclic_sz)
                            write_off = 0;
                    }
                    InterlockedExchangeAdd64(&g_cap_pos, (LONG64)MIC_STEREO_BYTES);
                }
                if (log_frames < 5 || (log_frames % 100) == 0) {
                    umi_log("mic: frame #%u peak=%d (op=0x%x len=%u st=0x%x sz=%u off=%u)\n", log_frames, peak,
                            g_mic_last_op, g_mic_last_len, g_mic_last_st, g_mic_last_sz, g_mic_last_off);
                }
                log_frames++;
                if (!InterlockedCompareExchange(&g_cap_stop, 0, 0)) {
                    submit_read_period(p);
                }
            }
        }
        umi_sleep_ms(2);
    }

    mic_stream_close_hw();
    PsTerminateSystemThread(STATUS_SUCCESS);
}

BOOLEAN umi_mic_open(void)
{
    if (!g_cap_lock_init) {
        KeInitializeMutex(&g_cap_lock, 0);
        KeInitializeMutex(&g_hw_lock, 0);
        g_cap_lock_init = TRUE;
    }
    return TRUE;
}

void umi_mic_close(void)
{
    umi_mic_stop_capture();
    if (g_tx_swrm) {
        umi_unmap_io((void *)g_tx_swrm, TX_SWRM_SIZE);
        g_tx_swrm = NULL;
    }
    if (g_tx_macro) {
        umi_unmap_io((void *)g_tx_macro, TX_MACRO_SIZE);
        g_tx_macro = NULL;
    }
    if (g_lpi_tlmm) {
        umi_unmap_io((void *)g_lpi_tlmm, LPI_TLMM_SIZE);
        g_lpi_tlmm = NULL;
    }
    g_mic_hw_ready = FALSE;
}

BOOLEAN umi_mic_start_capture(u8 *cyclic_buf, u32 cyclic_size)
{
    if (!g_cap_lock_init)
        umi_mic_open();
    KeWaitForSingleObject(&g_cap_lock, Executive, KernelMode, FALSE, NULL);
    if (g_cap_thread) {
        KeReleaseMutex(&g_cap_lock, FALSE);
        return TRUE;
    }
    g_cap_cyclic = cyclic_buf;
    g_cap_cyclic_sz = cyclic_size;
    InterlockedExchange64(&g_cap_pos, 0);
    InterlockedExchange(&g_cap_stop, 0);

    HANDLE th = NULL;
    NTSTATUS st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, CaptureThread, NULL);
    if (NT_SUCCESS(st)) {
        ObReferenceObjectByHandle(th, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&g_cap_thread, NULL);
        ZwClose(th);
    }
    KeReleaseMutex(&g_cap_lock, FALSE);
    return NT_SUCCESS(st);
}

void umi_mic_stop_capture(void)
{
    if (!g_cap_lock_init)
        return;
    KeWaitForSingleObject(&g_cap_lock, Executive, KernelMode, FALSE, NULL);
    if (g_cap_thread) {
        InterlockedExchange(&g_cap_stop, 1);
        KeWaitForSingleObject(g_cap_thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(g_cap_thread);
        g_cap_thread = NULL;
    }
    g_cap_cyclic = NULL;
    g_cap_cyclic_sz = 0;
    KeReleaseMutex(&g_cap_lock, FALSE);
}

u64 umi_mic_get_position(void)
{
    return (u64)InterlockedCompareExchange64(&g_cap_pos, 0, 0);
}

#include "umi_ultra.c"
