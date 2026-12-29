#!/usr/bin/env python3
"""Mi 10 (umi) patches applied to the woa-pipa QualcommPEP SM8250 tree copy before building."""

import sys, os

root = sys.argv[1]


def patch(rel, old, new, count=1):
    p = os.path.join(root, rel)
    s = open(p, encoding='utf-8', errors='surrogateescape').read()
    n = s.count(old)
    if n != count:
        sys.exit(f'patch failed: {rel}: expected {count} match(es), found {n}: {old[:60]!r}')
    open(p, 'w', encoding='utf-8', errors='surrogateescape').write(s.replace(old, new))
    print('patched', rel)


# 1. woa-pipa ships the GCC/TLMM/RSC mapping gate hard-closed (returns FALSE), so the hardware probes
#    (GPLL0, clock sentinel, TLMM pin, RSC) can never pass and PEP0 fails start (0xC000009E).
patch(
    'Framework/PEP/8250/src/mmio_win.c',
    'static BOOLEAN production_mmio_ownership_verified(VOID)\n{\n    return FALSE;',
    'static BOOLEAN production_mmio_ownership_verified(VOID)\n{\n    return TRUE; /* umi: PEP0 is the only HLOS owner of GCC/TLMM/DRV2 on this platform */',
)
# 2. Scrub stale CMD_WAIT on idle, unprogrammed TCS slots (seen: AMC0 wait=3, enable=0; umi-audio/umi-sensors
#    rpmh_rails() leave exactly that). Several qcpep checks treat wait != 0 as "slot in use".
patch(
    'Framework/PEP/8250/src/hw_win.c',
    """    for (slot = 0; slot < MOLOKAI_WIN_AMC_CNT; ++slot) {
        ULONG status_a = 0, status_b = 0, ctrl_a = 0, ctrl_b = 0;
        ULONG cmds_a = 0, cmds_b = 0, wait_a = 0, wait_b = 0;
""",
    """    for (slot = 0; slot < MOLOKAI_WIN_TCS_TOTAL; ++slot) {
        ULONG st = 0, ct = 0, en = 0, wt = 0, back = 0;
        if (o->rpmh.io.read32(o->rpmh.io.ctx, TCS_STATUS(slot), &st) &&
            o->rpmh.io.read32(o->rpmh.io.ctx, TCS_CONTROL(slot), &ct) &&
            o->rpmh.io.read32(o->rpmh.io.ctx, TCS_ENABLE(slot), &en) &&
            o->rpmh.io.read32(o->rpmh.io.ctx, TCS_WAIT(slot), &wt)) {
            if (wt && !en && (st & TCS_STATUS_IDLE) && st != UINT32_MAX &&
                !(ct & (TCS_CONTROL_AMC_MODE_EN | TCS_CONTROL_AMC_TRIGGER))) {
                WRITE_REGISTER_ULONG((PULONG)((PUCHAR)o->mmio.rsc.base + TCS_WAIT(slot)), 0u);
                back = READ_REGISTER_ULONG((PULONG)((PUCHAR)o->mmio.rsc.base + TCS_WAIT(slot)));
                wt |= back ? 0x80000000u : 0u;
            }
            TraceEvents(TRACE_LEVEL_INFORMATION, TRACE_RPMH,
                        "rpmh: umi TCS%lu status=%08lX control=%08lX enable=%08lX wait=%08lX (scrubbed if idle)",
                        slot, st, ct, en, wt);
        }
    }
    for (slot = 0; slot < MOLOKAI_WIN_AMC_CNT; ++slot) {
        ULONG status_a = 0, status_b = 0, ctrl_a = 0, ctrl_b = 0;
        ULONG cmds_a = 0, cmds_b = 0, wait_a = 0, wait_b = 0;
""",
)
# 3. RSC DRV2 must stay unmapped at PrepareHardware: hw_backend_win_d0_map_rsc() maps it per PnP/D0 generation
#    only when mmio.rsc is empty (otherwise D0 returns STATUS_DEVICE_NOT_READY and RPMh is never admitted).
patch(
    'Framework/PEP/8250/src/mmio_win.c',
    '    if (NT_SUCCESS(st))\n        st = map_one(&mmio->rsc, HLOS_RSC_DRV2_PHYS, RSC_DRV2_BYTES, PAGE_READWRITE | PAGE_NOCACHE);\n',
    '    /* umi: DRV2 is mapped by the D0/PnP path (hw_backend_win_d0_map_rsc) */\n',
)
# 4. CPU speed: SM8250 has no CPUCP firmware. Use the EPSS hardware blocks (3 CPU groups) instead of the SCMI transport.
import shutil

here = os.path.dirname(os.path.abspath(__file__))
shutil.copyfile(os.path.join(here, 'epss_transport.c'), os.path.join(root, 'Framework/PEP/8250/src/soc_transport.c'))
print('replaced soc_transport.c')
patch('Framework/PEP/8250/inc/soc_model.h', '#define MOLOKAI_DOMAIN_CNT 2u', '#define MOLOKAI_DOMAIN_CNT 3u')
patch('SystemLibs/SCMI/8250/inc/perf_target.h', '#define PERF_TARGET_DOMAINS 2u', '#define PERF_TARGET_DOMAINS 3u')
t = 'SystemLibs/SCMI/8250/src/perf_target.c'
patch(
    t,
    'capacity[PERF_TARGET_DOMAINS] = {1024u, 1208u};',
    'capacity[PERF_TARGET_DOMAINS] = {448u, 1024u, 1024u}; /* sm8250.dtsi */',
)
patch(
    t,
    'minimum_hz[PERF_TARGET_DOMAINS] = {556800000u, 806400000u};',
    'minimum_hz[PERF_TARGET_DOMAINS] = {691200000u, 710400000u, 844800000u};',
)
patch(
    t,
    '''    if (!domain || !core || (affinity & 0xffu) || cluster >= PERF_TARGET_DOMAINS ||
        number >= (cluster ? 2u : 6u))
        return 0;
    *domain = cluster;
    *core = number;
''',
    '''    /* SM8250: one cluster, cores 0-3 small, 4-6 big, 7 prime */
    if (!domain || !core || (affinity & 0xffu) || cluster || number >= PERF_TARGET_CPUS)
        return 0;
    *domain = number < 4u ? 0u : number < 7u ? 1u : 2u;
    *core = number < 4u ? number : number < 7u ? number - 4u : 0u;
''',
)
patch(t, 'for (i = 0u; i < PERF_TARGET_DOMAINS; ++i)', 'for (i = 0u; i < sizeof(windows) / sizeof(windows[0]); ++i)')
# 5. This phone's firmware tables have no CCGP list (ACPI name -> CPU). Fall back to the names in its DSDT.
c = 'Framework/PEP/src/cpu_device.c'
patch(
    c,
    '''    status = registry_query_resource(L"CCGP", &buffer, &bytes);
    if (!NT_SUCCESS(status))
        goto done;
    status = STATUS_DEVICE_CONFIGURATION_ERROR;
    if (!cpu_topology_decode(buffer, bytes, topology) || topology->count != MOLOKAI_CPU_CNT)
        goto done;
''',
    '''    status = registry_query_resource(L"CCGP", &buffer, &bytes);
    if (!NT_SUCCESS(status)) {
        static const char prefix[] = "\\\\_SB.SYSM.CLUS.CPU";
        RtlZeroMemory(topology, sizeof(*topology));
        for (ULONG i = 0u; i < MOLOKAI_CPU_CNT; ++i) {
            cpu_identity_t* cpu = &topology->cpus[i];
            RtlCopyMemory(cpu->path, prefix, sizeof(prefix) - 1u);
            cpu->path[sizeof(prefix) - 1u] = (char)('0' + i);
            if (!perf_target_core((uint64_t)i << 8, &cpu->domain, &cpu->core)) {
                status = STATUS_DEVICE_CONFIGURATION_ERROR;
                goto done;
            }
        }
        topology->count = MOLOKAI_CPU_CNT;
        status = STATUS_DEVICE_CONFIGURATION_ERROR;
    } else {
        status = STATUS_DEVICE_CONFIGURATION_ERROR;
        if (!cpu_topology_decode(buffer, bytes, topology) || topology->count != MOLOKAI_CPU_CNT)
            goto done;
    }
''',
)
# 6. GPU CX power at D0 entry (INF switch GpuCxEnable)
shutil.copyfile(os.path.join(here, 'umi_gpu_power.c'), os.path.join(root, 'Framework/PEP/8250/src/umi_gpu_power.c'))
d = 'Framework/PEP/src/device.c'
(
    patch(d, '    bus_dcvs_start(dev);\n', '    umi_gpu_power_on();\n    bus_dcvs_start(dev);\n', 1)
    if open(os.path.join(root, d), errors='surrogateescape').read().count('    bus_dcvs_start(dev);\n') == 1
    else patch(d, '    bus_dcvs_start(dev);\n', '    umi_gpu_power_on();\n    bus_dcvs_start(dev);\n', 2)
)
p = os.path.join(root, d)
s = open(p, encoding='utf-8', errors='surrogateescape').read()
i = s.index('\n', s.rindex('#include ')) + 1
open(p, 'w', encoding='utf-8', errors='surrogateescape').write(s[:i] + 'VOID umi_gpu_power_on(VOID);\n' + s[i:])
v = 'qcpep8250/QcPep8250.vcxproj'
patch(
    v,
    '    <ClCompile Include="..\\Framework\\PEP\\8250\\src\\soc_transport.c">',
    '    <ClCompile Include="..\\Framework\\PEP\\8250\\src\\umi_gpu_power.c" />\n    <ClCompile Include="..\\Framework\\PEP\\8250\\src\\soc_transport.c">',
)
# 7. The SM8250 bus table has no CPU -> system cache route (Linux sm8250.c: chm_apps links to qns_llcc). Needed for the CPU's memory speed vote.
r = 'Framework/PEP/8250/src/icb_routes_8250.inc'
p = os.path.join(root, r)
s = open(p).read()
a = s.index('icb_hops[] = {')
hops = s[a : s.index('};', a)].count('u}')
patch(r, '};\nconst unsigned int icb_hop_cnt', '    {1u, 14u},\n};\nconst unsigned int icb_hop_cnt')
patch(
    r,
    '};\nconst unsigned int icb_route_cnt',
    '    {1u, 14u, %du, 1u}, /* ICBID_MASTER_APPSS_PROC -> ICBID_SLAVE_LLCC */\n};\nconst unsigned int icb_route_cnt'
    % hops,
)
print('route APPSS -> LLCC uses hop', hops)
