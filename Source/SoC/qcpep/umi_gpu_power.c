/* Mi 10 (SM8250): power and clocks of the GPU's always-needed part (CX), so that the GPU SMMU and the GMU can be used.
 * Same steps as Linux gpucc-sm8250. Does nothing when CX is already on, because the GMU may then be running. */
#include "driver.h"
#include "trace.h"
#include "umi_gpu_power.tmh"

static PUCHAR map(ULONGLONG address, SIZE_T bytes)
{
    PHYSICAL_ADDRESS physical;
    physical.QuadPart = (LONGLONG)address;
    return MmMapIoSpaceEx(physical, bytes, PAGE_READWRITE | PAGE_NOCACHE);
}

static ULONG rd(PUCHAR b, ULONG o)
{
    return READ_REGISTER_ULONG((PULONG)(b + o));
}

static VOID wr(PUCHAR b, ULONG o, ULONG v)
{
    WRITE_REGISTER_ULONG((PULONG)(b + o), v);
}

static VOID on(PUCHAR b, ULONG o, ULONG bits)
{
    wr(b, o, rd(b, o) | bits);
    KeStallExecutionProcessor(10);
}

VOID umi_gpu_power_on(VOID)
{
    PUCHAR gcc, vote, gpucc, gmu;
    ULONG t;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || registry_query_u_long(L"GpuCxEnable", 0u) != 1u)
        return;
    gcc = map(0x00171000u, 0x1000u);
    vote = map(0x00152000u, 0x1000u);
    gpucc = map(0x03D90000u, 0x9000u);
    gmu = map(0x03D7E000u, 0x1000u);
    if (!gcc || !vote || !gpucc || !gmu)
        goto done;
    on(gcc, 0x004u, 1u); /* gcc_gpu_cfg_ahb_clk: without it GPUCC does not answer */
    if (rd(gpucc, 0x1540u) & 0x80000000u)
        goto done;                                /* already on */
    on(vote, 0x000u, (1u << 15) | (1u << 16));    /* gcc_gpu_gpll0(_div)_clk_src */
    on(gcc, 0x00Cu, 1u);                          /* gcc_gpu_memnoc_gfx_clk */
    on(gcc, 0x018u, 1u);                          /* gcc_gpu_snoc_dvm_gfx_clk */
    on(gpucc, 0x1078u, 1u);                       /* gpu_cc_ahb_clk */
    on(gpucc, 0x109Cu, 1u);                       /* gpu_cc_cxo_clk */
    wr(gpucc, 0x106Cu, rd(gpucc, 0x106Cu) & ~1u); /* CX power switch on */
    for (t = 0u; t < 1000u && !(rd(gpucc, 0x1540u) & 0x80000000u); ++t)
        KeStallExecutionProcessor(10);
    if (!(rd(gpucc, 0x1540u) & 0x80000000u)) {
        TraceEvents(TRACE_LEVEL_ERROR, TRACE_RESOURCE, "gpu: CX did not switch on");
        goto done;
    }
    on(gpucc, 0x5000u, 1u); /* gpu_cc_hlos1_vote_gpu_smmu_clk */
    on(gpucc, 0x107Cu, 1u); /* gpu_cc_crc_ahb_clk */
    on(gpucc, 0x1088u, 1u); /* gpu_cc_cx_apb_clk */
    on(gpucc, 0x108Cu, 1u); /* gpu_cc_cx_snoc_dvm_clk */
    on(gpucc, 0x1004u, 1u); /* gpu_cc_cxo_aon_clk */
    /* GMU clock: 200 MHz from GPLL0 / 2 */
    wr(gpucc, 0x1124u, (rd(gpucc, 0x1124u) & ~0x71Fu) | (6u << 8) | 2u);
    wr(gpucc, 0x1120u, rd(gpucc, 0x1120u) | 1u);
    for (t = 0u; t < 500u && (rd(gpucc, 0x1120u) & 1u); ++t)
        KeStallExecutionProcessor(1);
    on(gpucc, 0x1098u, 1u); /* gpu_cc_cx_gmu_clk */
    for (t = 0u; t < 500u && (rd(gpucc, 0x1098u) & 0x80000000u); ++t)
        KeStallExecutionProcessor(1);
    on(gcc, 0x154u, 1u); /* gcc_ddrss_gpu_axi_clk */
    /* As Linux a6xx_gmu_fw_start: no FAL10 votes, keep the GMU memory */
    wr(gmu, 0x3C0u, 1u);
    wr(gmu, 0x3C4u, 1u);
    wr(gmu, 0x730u, 1u);
    TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_RESOURCE, "gpu: CX on, gdscr=%08X gmu clock=%08X", rd(gpucc, 0x106Cu),
                rd(gpucc, 0x1098u));
done:
    if (gcc)
        MmUnmapIoSpace(gcc, 0x1000u);
    if (vote)
        MmUnmapIoSpace(vote, 0x1000u);
    if (gpucc)
        MmUnmapIoSpace(gpucc, 0x9000u);
    if (gmu)
        MmUnmapIoSpace(gmu, 0x1000u);
}
