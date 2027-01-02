#!/usr/bin/env python3
"""Render-only qcdx8280 (A690 -> A650) package in pkg-ro/, for Qualcomm's own qcsmmu (no umi-smmu display table).
usage (inside umi-woa-dev, repo at /ws): build_render_only.py <rev> [--display]
--display: real Display-class adapter in pkg-disp/; umi-display.sys (must be loaded first) supplies the display functions.
"""

import shutil, subprocess, sys
from pathlib import Path

R = Path('/ws')
A = R / 'gpu-port/a690'
DISPLAY = '--display' in sys.argv
O = A / ('pkg-disp' if DISPLAY else 'pkg-ro')
O.mkdir(exist_ok=True)
rev = int(sys.argv[1])
C = ['-certs', str(R / 'tools/cert/umi-cs.crt'), '-key', str(R / 'tools/cert/umi-cs.key'), '-h', 'sha256']
for f in (A / 'pkg').iterdir():
    if (
        f.suffix.lower() in ('.bat', '.cer', '.cat', '.log')
        or f.name in ('qcdxkm8280.sys', 'qcdx8280.inf')
        or f.name == 'qcdxwsaum.img'
        or (O / f.name).exists()
    ):
        continue
    shutil.copy2(f, O / f.name)
# qcsmmu8250 only publishes the GPU SMMU ({9833C712}). The 690 configs ask for its display SMMU ({36079AE4}); the adapter waits
# 30 s for it and fails. Point the adapter-wide entry at the GPU SMMU; blank it for the unused rotator/crypto engines (= no SMMU).
DISP, GPU = bytes.fromhex('e49a0736e8782d45af500cff78b2f1ca'), bytes.fromhex('12c733989232fb4fb0f42bd20e1f7f66')
for n, new, cnt in (
    ('qcdxkmext8280_QRD.bin', GPU, 1),
    ('qcdxkmbase8280.bin', bytes(16), 2),
    ('qcdxkmbase8280_54.bin', bytes(16), 2),
    ('qcdxkmbase8280_75.bin', bytes(16), 2),
):
    b = (A / 'pkg' / n).read_bytes()
    assert b.count(DISP) == cnt, (n, b.count(DISP))
    b = b.replace(DISP, new)
    if 'base' in n:  # GMU page table: SMMU context type 4 on A690, 3 on A650 (qcsmmu8250 publishes GPU types 0..3)
        g = b'GraphicsGmuPT\0\0\0\x08\0'
        assert b.count(g + b'\x04') == 1, n
        b = b.replace(g + b'\x04', g + b'\x03')
    if (
        'base' in n
    ):  # GPU speed steps: the A690 table (690..270 MHz, start step 6 = 410 MHz) becomes this phone's (A650 speed bin 0: kona-v2-gpu.dtsi). Voltage levels are the
        # kernel's (NOM 256, SVS_L2 224, SVS_L1 192, SVS_L0 144, SVS 128, LOW_SVS 64); 560 and 465 only fill the two spare steps at the level of the next higher real one.
        # Bandwidth: always step 3.
        import struct as _s

        b = bytearray(b)
        T = b'\0\0\x08\0'
        f0 = b.index(b'GRAPHICS_FREQ_CONTROL\0')
        w0 = b.index(b'GRAPHICS_BW_CONTROL\0')
        U = lambda o: _s.unpack_from('<Q', b, o)[0]
        V, W_ = 0x802B5FFD, 0xA02B5FFD
        hz = {
            587: (256, V),
            560: (256, V),
            525: (224, V),
            510: (224, V),
            490: (192, W_),
            465: (192, W_),
            441.6: (144, W_),
            400: (128, W_),
            305: (64, W_),
        }
        # At the start the driver takes the slowest step above about 405 MHz (441.6). SpeedThread in umi-display.c then chooses the step by load. Spare steps are
        # filled at the top, 1 kHz apart, because steps must differ.
        real = [525, 490, 441.6, 400, 305]
        short = {3: [441.6, 305], 4: [490, 400, 305], 5: [525, 490, 400, 305]}
        lad = {k: [587 - i_ / 1000 for i_ in range(max(k - 5, 1))] + short.get(k, real) for k in range(3, 10)}
        hz.update({m: (256, V) for l in lad.values() for m in l if m > 560})
        if '--mhz' in sys.argv:  # test build: every step at this speed (1 kHz apart), voltage as for 587
            M_ = float(sys.argv[sys.argv.index('--mhz') + 1])
            lad = {k: [M_ - i_ / 1000 for i_ in range(k)] for k in lad}
            hz = {m: (256, V if M_ >= 525 else W_) for l in lad.values() for m in l}
        st = []
        q_ = f0  # steps of this file: 250..700 MHz, highest first
        while (q_ := b.find(b'PSTATE\0' + T, q_, w0)) >= 0:
            if U(q_ + 0x17):
                assert (
                    U(q_ + 0x0B) == len(st)
                    and 250e6 < U(q_ + 0x17) < 800e6
                    and 64 <= U(q_ + 0x4B) <= 432
                    and U(q_ + 0x57) >> 24 == 0x88
                ), (n, hex(q_))
                st.append(q_)
            q_ += 8
        for q_, m in zip(st, lad[len(st)]):
            _s.pack_into('<Q', b, q_ + 0x17, round(m * 1000000))
            _s.pack_into('<Q', b, q_ + 0x4B, hz[m][0])
            _s.pack_into('<Q', b, q_ + 0x57, hz[m][1])
        for base, now in ((f0, 0), (w0, 3)):
            z = b.index(b'TRUE\0', base) + 5
            assert (
                b[z : z + 4] == T
                and b[z + 12 : z + 16] == T
                and U(z + 4) == U(z + 16)
                and (base == w0 or U(U(z + 4) and st[U(z + 4)] + 0x17 or st[0] + 0x17) > 0)
                and U(z + 4) < 12
            ), (n, b[z : z + 32].hex())
            _s.pack_into('<Q', b, z + 4, now)
            _s.pack_into('<Q', b, z + 16, now)
        b = bytes(b)
        print('[+]', n, 'Adreno 650 speed table,', len(st), 'steps, start', lad[len(st)][0], 'MHz')
    (O / n).write_bytes(b)
subprocess.run(
    [
        'python3',
        str(A / 'port/patch_qcdx8280.py'),
        '--in-sys',
        str(A / 'extracted/qcdxkm8280.sys'),
        '--gmu',
        str(R / 'gpu-port/firmware/a650_gmu.bin'),
        '--sqe',
        str(R / 'gpu-port/firmware/a650_sqe.fw'),
        '--out-sys',
        '/tmp/k.sys',
        '--rev',
        str(rev),
        '--render-only',
        '--diag-line',
    ],
    check=True,
)
if (
    DISPLAY
):  # DriverEntry's "bl DxgkInitialize" goes through a cave: umi-display's HookInit(drv, reg, data, DxgkInitialize) if it is loaded
    import struct

    sys.path.insert(0, str(A / 'port'))
    import patch_qcdx8280 as q, pefile

    d = bytearray(Path('/tmp/k.sys').read_bytes())
    pe = pefile.PE(data=bytes(d))
    C0, INIT, CALL = 0xAF20, 0x167C60, 0x14D44
    bl = lambda pc, to: 0x94000000 | (((to - pc) >> 2) & 0x3FFFFFF)
    co, ca = pe.get_offset_from_rva(CALL), pe.get_offset_from_rva(C0)
    assert struct.unpack_from('<I', d, co)[0] == bl(CALL, INIT)
    assert struct.unpack_from('<2I', d, ca) == q.UMI_CAVE_ORIG_PROLOGUE
    struct.pack_into('<I', d, co, bl(CALL, C0))
    struct.pack_into(
        '<7I',
        d,
        ca,
        q.encode_adrp(C0, 0x2E7000, 9),
        q.encode_ldr_uoff64(9, 9, 0xE00),
        q.encode_adrp(C0 + 8, 0x167000, 3),
        q.encode_add_imm(3, 3, 0xC60),
        q.encode_cbz_x(9, C0 + 16, C0 + 24),
        0xD61F0120,
        q.encode_b(C0 + 24, INIT),
    )
    # PC_DBG_ECO_CNTL (0x9e00, prim FIFO threshold) in the register table at 0x182A58: 0x400200 is the A680 value, A650 needs 0x300200 (Linux a6xx_catalog)
    fo = pe.get_offset_from_rva(0x182A70)
    assert struct.unpack_from('<2I', d, fo) == (0x9E00, 0x400200)
    struct.pack_into('<I', d, fo + 4, 0x300200)
    print('[+] prim FIFO threshold 0x300200')
    # Screen surfaces also reserve an address in Qualcomm's own MDP page table, which does not exist here (CreateAllocation -> C0000017).
    # umi-display maps the pages itself: 2F7538(.., x4 = allocation record) returns success with no reservation (+160 address, +168 handle = 0; all users check for 0).
    ro = pe.get_offset_from_rva(0x2F7538)
    assert struct.unpack_from('<4I', d, ro) == (0xD503237F, 0xA9BF53F3, 0xA9BE7BFD, 0x910003FD), [
        hex(x) for x in struct.unpack_from('<4I', d, ro)
    ]
    struct.pack_into('<4I', d, ro, 0xF900509F, 0xF900549F, 0x52800000, 0xD65F03C0)
    print('[+] no MDP page-table reservation for screen surfaces')
    # Tell the upper layers and the D3D drivers the truth: Adreno 650 (0x50028A, id 0x28A0014, number 650) instead of 690. As a "690" they program 8 render units
    # (PC/VFD_POWER_CNTL = 7, A690 cache offsets) and the first full-screen frame hangs the GPU. Only the reported copy changes; the power-up code keeps its own value.
    lit = lambda pc, to, r: 0x18000000 | (((to - pc) >> 2) & 0x7FFFF) << 5 | r
    rd = lambda r: struct.unpack_from('<I', d, pe.get_offset_from_rva(r))[0]
    assert rd(0x3B1BF4) == 0x50028A and rd(0x3B1B98) == 0x28A0014
    for b in (0x344F04, 0x34A064):
        for r, old, new in (
            (b, 0xB950A6A9, lit(b, 0x3B1BF4, 9)),
            (b + 8, 0xB950AEA8, 0x52800008 | 650 << 5),
            (b + 16, 0xB950AAA9, lit(b + 16, 0x3B1B98, 9)),
        ):
            assert rd(r) == old, (hex(r), hex(rd(r)))
            struct.pack_into('<I', d, pe.get_offset_from_rva(r), new)
    print('[+] reported to D3D as Adreno 650')
    # Mid-frame preemption off (the driver's own "Preemption" setting, default 0x1A -> 1): the desktop interrupts a busy WebGL frame about 90 times a second and the GPU then froze at random places
    # (Aquarium, #142-#152: also at 305 MHz, with LRZ off, with clock gating on). Windows switches between whole command buffers instead.
    if (
        '--native-zap' in sys.argv
    ):  # 5591 test: the driver loads the GPU security firmware (qcdxkmsuc8280.mbn = this phone's a650_zap) itself through qcpil8250 (requests 9c41241c, 9c412410, image 13), as Qualcomm made it.
        # Before: umi-gpupwr.sys placed it in memory and the driver called TrustZone directly. Afterwards the same register clean-up and SMMU aperture call as before. If loading fails, the GPU start fails (code 43).
        import pefile as pf_

        ko_ = (A / 'extracted/qcdxkm8280.sys').read_bytes()
        po_ = pf_.PE(data=ko_, fast_load=True)
        og_ = lambda r: struct.unpack_from('<I', ko_, po_.get_offset_from_rva(r))[0]
        zg_ = pe.get_offset_from_rva
        assert struct.unpack_from('<I', d, zg_(0x3506A8))[0] == 0x52800000
        struct.pack_into('<I', d, zg_(0x3506A8), og_(0x3506A8))  # open the loader interface at start
        tail_ = [
            struct.unpack_from('<I', d, zg_(r))[0] for r in range(0x34F5A4, 0x34F5D0, 4)
        ]  # the 11 clean-up instructions
        new_ = [
            og_(0x34F578),
            og_(0x34F57C),
            0x34000000 | ((0x34F404 - 0x34F580) >> 2 & 0x7FFFF) << 5,
        ] + tail_  # mov x0,x22; bl load; cbz w0 -> start failed; clean-up
        r_ = 0x34F578 + 4 * len(new_)
        new_ += [q.encode_b(r_, 0xB3D0)]
        new_ += [0xD503201F] * ((0x34F5D4 - 0x34F578) // 4 - len(new_))
        struct.pack_into(f'<{len(new_)}I', d, zg_(0x34F578), *new_)
        print('[+] GPU security firmware through qcpil8250')
    if '--preempt' not in sys.argv:
        o_ = pe.get_offset_from_rva(0x351B58)
        assert struct.unpack_from('<I', d, o_)[0] == 0x52800349
        struct.pack_into('<I', d, o_, 0x52800029)
        print('[+] mid-frame preemption off')
    if (
        '--video' in sys.argv
    ):  # engine filter cave: turn off only MDP blit (7), rotator (6) and engine 3; keep 3D (8), copy (4) and the video engines (5, 2, 1)
        ec = pe.get_offset_from_rva(0xB2F8)
        assert struct.unpack_from('<7I', d, ec) == (
            0x710022DF,
            0x54000080,
            0x710012DF,
            0x54000040,
            0xB900029F,
            0xB9400288,
            q.encode_b(0xB2F8 + 24, 0x32BA78),
        )
        struct.pack_into(
            '<7I',
            d,
            ec,
            0x52801908,
            0x1AD62508,
            0x36000048,
            0xB900029F,
            0xB9400288,
            q.encode_b(0xB2F8 + 20, 0x32BA78),
            0xD503201F,
        )
        print('[+] video engines on')
        # video SMMU contexts: hardware 6.1.0 reads table 0x21FFE0 (5 contexts, banks 10/14/12/15/59 = 8280). SM8250 (stock qcsmmu8250 INF, Android kona-vidc.dtsi) has 4: banks 10/12/11/13.
        # The driver's own table at 0x220400 has exactly those four (same address ranges as Android) as its first entries; copy them and set the count to 4.
        T, U = pe.get_offset_from_rva(0x21FFE0), pe.get_offset_from_rva(0x220400)
        n = 16 + 4 * 0x48
        assert struct.unpack_from('<I', d, T)[0] == struct.unpack_from('<I', d, U)[0] == 5 and [
            struct.unpack_from('<I', d, U + 16 + i * 0x48 + 12)[0] for i in range(4)
        ] == [10, 12, 11, 13]
        d[T : T + n] = d[U : U + n]
        struct.pack_into('<I', d, T, 4)
        d[T + n : T + n + 0x48] = bytes(0x48)
        print('[+] video SMMU contexts = SM8250')
        # hardware 6.1.0 sets flag bits 24+25; bit 25 = "non-secure picture buffers have their own SMMU context (type 5)", which SM8250 does not have (orr w9,w8,#0x3000000 -> #0x1000000)
        # VedCheckAndEnableFWFeatures (0x399968) sends HFI_CMD_SYS_SET_FEATURES (0x110007). The SM8250 firmware does not know it and stops (dxva_venus.c:1006), so every decode hangs. All feature bits are 0 here: return success.
        ff = pe.get_offset_from_rva(0x399968)
        assert struct.unpack_from('<2I', d, ff) == (0xD503237F, 0xA9BA7BFD), hex(struct.unpack_from('<I', d, ff)[0])
        struct.pack_into('<2I', d, ff, 0x52800000, 0xD65F03C0)
        print('[+] no SET_FEATURES command to the video firmware')
        if (
            '--vidbig' in sys.argv
        ):  # test: VedHfi6XHTDecCalcIntbufSize (0x3A6520) returns twice the work buffer sizes; the SM8250 firmware refuses H.264 because one is too small (dx_h264_decoder.c:1610). Uses the first 6 instructions of a trace-only block.
            g = pe.get_offset_from_rva
            add = struct.unpack_from('<I', d, g(0x3A7130))[0]
            assert add == 0x0B1500C8, hex(add)
            struct.pack_into(
                '<6I',
                d,
                g(0x3A70C4),
                q.encode_b(0x3A70C4, 0x3A70F8),
                add,
                0x531F7908,
                0x531F7AD6,
                0x531F7A94,
                q.encode_b(0x3A70D8, 0x3A7134),
            )
            struct.pack_into('<I', d, g(0x3A7130), q.encode_b(0x3A7130, 0x3A70C8))
            print('[+] decoder work buffers doubled')
        if (
            '--vidbig' not in sys.argv
        ):  # H.264 work buffers for the SM8250 firmware (measured, boot #207): persist 15,665,920 at 1080p (x4), motion vectors for 32 pictures instead of 17/8 (33 x 9/8)
            g = pe.get_offset_from_rva
            old = struct.unpack_from('<I', d, g(0x3A6ED8))[0]
            assert old == 0x1B037D49, hex(old)
            struct.pack_into('<I', d, g(0x3A6ED8), 0x0B0A1549)  # add w9, w10, w10, lsl #5
            # persist: this firmware keeps its bin area (6 bytes per pixel, w20, which the driver allocates as a buffer of its own) inside the persist buffer. x4 alone was measured at 1080p and is too small for 1440p and 4K
            # (firmware stop dx_h264_decoder.c:1610, then every video is green until a restart). Now the larger of persist x 4 and persist + bin area. Written over a trace-only block.
            struct.pack_into(
                '<6I',
                d,
                g(0x3A70C4),
                0x0B560ED6,
                0x0B1402A9,
                0x531E76B5,
                0x6B0902BF,
                0x1A8922B5,
                q.encode_b(0x3A70D8, 0x3A70FC),
            )  # add w22,w22,w22,lsr #3 ; add w9,w21,w20 ; lsl w21,w21,#2 ; cmp w21,w9 ; csel w21,w21,w9,hs
            print('[+] H.264 work buffers = SM8250 firmware')
            # HEVC, same rule (boot #212: the firmware stopped at dx_h265_decoder.c:1043)
            old = struct.unpack_from('<I', d, g(0x3A6BFC))[0]
            assert old == 0x1B037D48, hex(old)
            struct.pack_into('<I', d, g(0x3A6BFC), 0x0B0A1548)  # add w8, w10, w10, lsl #5
            assert struct.unpack_from('<I', d, g(0x3A6E5C))[0] == 0xB942E108
            struct.pack_into(
                '<4I', d, g(0x3A6E58), 0x0B560ED6, 0x531D72B5, q.encode_b(0x3A6E60, 0x3A70FC), 0xD503201F
            )  # motion vectors x 9/8, persist x 8
            print('[+] HEVC work buffers = SM8250 firmware')
        # 0x9A68 (send a request to a lower driver) used its first argument without a check. After a failed engine reset it is 0 (blue screen 0x7E, boot #212): return STATUS_UNSUCCESSFUL. Written over the arguments of an error-log call.
        g = pe.get_offset_from_rva
        assert (
            struct.unpack_from('<I', d, g(0x9A90))[0] == 0xF9401688
            and struct.unpack_from('<I', d, g(0x9AAC))[0] == 0x52800905
        )
        struct.pack_into('<I', d, g(0x9A90), q.encode_b(0x9A90, 0x9AB0))
        struct.pack_into(
            '<7I',
            d,
            g(0x9AAC),
            q.encode_b(0x9AAC, 0x9AC8),
            0xB4000000 | ((0x9AC8 - 0x9AB0) >> 2) << 5 | 20,
            0xF9401688,
            q.encode_b(0x9AB8, 0x9A94),
            *[0xD503201F] * 3,
        )
        print('[+] missing lower driver object = error instead of a crash')
        if (
            '--workmode' in sys.argv
        ):  # send the work mode to the video firmware (Qualcomm's own setting Enable2StageWorkMode, INF below). Encoder: always one stage (0x4F4DC: leave before mode 2 is chosen)
            assert struct.unpack_from('<I', d, g(0x4F4DC))[0] == 0x540009C1, hex(
                struct.unpack_from('<I', d, g(0x4F4DC))[0]
            )
            struct.pack_into('<I', d, g(0x4F4DC), q.encode_b(0x4F4DC, 0x4F614))
            for r_ in (0x67080,):
                assert struct.unpack_from('<I', d, g(r_))[0] & 0xFFFFFC1F == 0xB9461009, hex(r_)
                struct.pack_into(
                    '<I', d, g(r_), 0x52800029
                )  # mov w9, #1: send it for encoders only; the decoder of this firmware stops at dx_video_decoder.c:398 when it gets a work mode (boot #220)
            print('[+] work mode sent, encoder one stage')
        if (
            '--d3d12video' in sys.argv
        ):  # D3D12 decoding uses separate output and reference pictures, which needs one more buffer (type 0xD). The SM8250 firmware wants its size to be LARGER than what it needs, the driver
            # sends exactly that size (checked at 0x6AFA0) -> firmware stop dx_h264_decoder.c:1802, and all video stays green until a restart. The memory is big enough, so report one byte more.
            assert struct.unpack_from('<3I', d, g(0x6AFBC)) == (0xF96A8E69, 0xB9400AC8, 0xB9001128), [
                hex(x) for x in struct.unpack_from('<3I', d, g(0x6AFBC))
            ]
            struct.pack_into('<3I', d, g(0x6AFBC), 0xB9400AC9, 0x11000529, 0xB9001109)
            print(
                '[+] D3D12 video: size of the extra picture buffer + 1'
            )  # ldr w9,[x22,#8] ; add w9,w9,#1 ; str w9,[x8,#0x10]
        if (
            '--hwenc' in sys.argv
        ):  # starting an encoder asks the secure world to move its buffers into protected memory (function at 0x312710, call at 0x3129DC). This phone always refuses, and the refusal was Windows stop 0x10E.
            # The video bridge gives these buffers to Android's firmware, which needs no protected memory, so the secure world is not asked at all: the function leaves as it does for 0 pages, with success.
            # (Ignoring the error afterwards was not enough: the phone hung or reset after such calls, one stop 0x101 = a core that answers no more.)
            assert struct.unpack_from('<I', d, g(0x312840))[0] == 0x340012ED, hex(struct.unpack_from('<I', d, g(0x312840))[0])  # cbz w13, out
            struct.pack_into('<I', d, g(0x312840), 0x14000097)  # b out
            print('[+] encoder: the secure world is not asked for protected memory')
        for rva, old, new in (
            (0x38A4C0, 0x36787C28, 0xD503201F),
            (0x38A4C8, 0xB8696AC9, 0x52800809),
        ):  # always give the video firmware its decode statistics buffer (driver: only in debug mode, 160 bytes x 17), for 64 pictures. The SM8250 firmware needs 32 x 160 and crashes at 0x6eb23 (null write) without one
            o = pe.get_offset_from_rva(rva)
            assert struct.unpack_from('<I', d, o)[0] == old, (hex(rva), hex(struct.unpack_from('<I', d, o)[0]))
            struct.pack_into('<I', d, o, new)
        print('[+] decode statistics buffer always on')
        if (
            '--vidlog' in sys.argv
        ):  # diagnosis only: VedStartEngine sends log mask 0x3F (all levels) instead of 0x18 (errors) to the video firmware
            for rva, old, new in (
                (0x60D84, 0x54000361, 0xD503201F),
                (0x60D8C, 0x363000CA, 0xD503201F),
                (0x60D90, 0xB9404AA8, 0x528007E8),
                (0x60D9C, 0x32130109, 0x2A0803E9),
            ):
                o = pe.get_offset_from_rva(rva)
                assert struct.unpack_from('<I', d, o)[0] == old, (hex(rva), hex(struct.unpack_from('<I', d, o)[0]))
                struct.pack_into('<I', d, o, new)
            print('[+] video firmware logs everything')
        pc = pe.get_offset_from_rva(0x384ED4)
        assert struct.unpack_from('<I', d, pc)[0] == 0x32080509
        struct.pack_into('<I', d, pc, 0x32080109)
        print('[+] video picture buffers in the common non-secure context')
    if (
        '--vidhook' in sys.argv
    ):  # video translation layer: VedHfiWQueueTryWrite (0x59970, every command to the video firmware) and VedHfiWQueueTryRead (0x59530, every reply) go to the
        # functions in slots 0x2E7E08 / 0x2E7E10 when those are filled (by umi-display / vidbridge). Empty slot = unchanged. Caves in the unused end of .text; cave+0x10 calls the original function.
        V = 0x17E590
        g = pe.get_offset_from_rva
        vo = g(0x17E000) + 0x590
        assert not any(d[vo : vo + 0x40]) and V + 0x40 <= 0x17E600
        for k, (fn, off) in enumerate(((0x59970, 0xE08), (0x59530, 0xE10))):
            c = V + k * 0x20
            assert struct.unpack_from('<2I', d, g(fn)) == (0xD503237F, 0xA9BB53F3), hex(fn)
            struct.pack_into(
                '<6I',
                d,
                vo + k * 0x20,
                q.encode_adrp(c, 0x2E7000, 16),
                q.encode_ldr_uoff64(16, 16, off),
                q.encode_cbz_x(16, c + 8, c + 16),
                0xD61F0200,
                0xD503237F,
                q.encode_b(c + 20, fn + 4),
            )
            struct.pack_into('<I', d, g(fn), q.encode_b(fn, c))
        # Third slot 0x2E7E18, called at the end of the video interrupt handler (0x451C0) when the interrupt carries no new fence number: the driver ignores those, but in Android mode they announce replies.
        c = V + 0x40
        assert (
            struct.unpack_from('<I', d, g(0x451C0))[0] == 0xB94027E8
            and c + 24 <= 0x17E600
            and not any(d[vo + 0x40 : vo + 0x58])
        )
        struct.pack_into(
            '<6I',
            d,
            vo + 0x40,
            q.encode_adrp(c, 0x2E7000, 16),
            q.encode_ldr_uoff64(16, 16, 0xE18),
            q.encode_cbz_x(16, c + 8, c + 16),
            0xD63F0200,
            0xB94027E8,
            q.encode_b(c + 20, 0x451C4),
        )
        struct.pack_into('<I', d, g(0x451C0), q.encode_b(0x451C0, c))
        for a in (
            0x3A66D0,
            0x3A68F4,
        ):  # VP9 motion buffer 0x880000 -> 0x8A0000: the Android decoder of the phone's firmware needs 0x898200 (movz w22, #0x88 / #0x8A, lsl #16)
            assert struct.unpack_from('<I', d, g(a))[0] == 0x52A01116, hex(a)
            struct.pack_into('<I', d, g(a), 0x52A01156)
        print('[+] hooks for the video translation layer (empty)')
    Path('/tmp/k.sys').write_bytes(d)
    print('[+] display hook at DxgkInitialize')
if '--ftrace' in sys.argv:
    subprocess.run(
        [
            'python3',
            str(R / 'gpu-port/gpumon/ftrace_patch.py'),
            '/tmp/k.sys',
            '/tmp/k.sys',
            str(A / 'port/ftrace-qcdx.map'),
        ],
        check=True,
    )
if '--ramtrace' in sys.argv:
    subprocess.run(
        [
            'python3',
            str(R / 'gpu-port/gpumon/ramtrace_patch.py'),
            '/tmp/k.sys',
            '/tmp/k.sys',
            str(A / 'port/ramtrace-qcdx.map'),
        ],
        check=True,
    )
if (
    '--merged' in sys.argv
):  # one file: display, video translation, video power, system cache and GPU power are appended to the driver; no helper drivers needed
    subprocess.run(['python3', str(R / 'gpu-port/umi-display/build_merged.py')], check=True)
    subprocess.run(
        ['python3', str(R / 'gpu-port/umi-display/merge_pe.py'), '/tmp/k.sys', '/tmp/o/helper.sys', '/tmp/km.sys'],
        check=True,
    )
    shutil.copyfile('/tmp/km.sys', '/tmp/k.sys')
subprocess.run(['osslsigncode', 'sign', *C, '-in', '/tmp/k.sys', '-out', '/tmp/k.signed.sys'], check=True)
shutil.copyfile('/tmp/k.signed.sys', O / 'qcdxkm8280.sys')
if (
    DISPLAY
):  # D3D11 (arm64 + arm64ec copies): default render-unit count 2 -> 3 (config +112C, +12C0, +12C4; this build has no 650 entry). +11F4 shares the register and must stay 2.
    n = 'qcdx11arm64xum8280.dll'
    u = bytearray((A / 'pkg' / n).read_bytes())
    pu = pefile.PE(data=bytes(u), fast_load=True)
    NOP = 0xD503201F
    if (
        '--video' in sys.argv
    ):  # the phone's signed video firmware has no VP9/VP8 code: do not add profiles 8, 9 (VP9) and 10 (VP8) to the decoder list, so programs decode them on the CPU. The list has 17 places for 17 numbers, the bounds check is not needed.
        old = struct.pack(
            '<9I',
            0xB9434268,
            0x7100451F,
            0x540000E2,
            0x91034509,
            0xB8297A74,
            0xB943426A,
            0x11000548,
            0xB9034268,
            0x1400000D,
        )
        assert u.count(old) == 2, u.count(old)
        u = bytearray(
            bytes(u).replace(
                old,
                struct.pack(
                    '<9I',
                    *(
                        (0x51002A89, 0x7100013F)
                        if '--vp9' in sys.argv
                        else (0x51002289, 0x7100093F) if '--hevc' in sys.argv else (0x51001A89, 0x7100113F)
                    ),
                    0x54000269,
                    0xB9434268,
                    0x91034509,
                    0xB8297A74,
                    0x11000508,
                    0xB9034268,
                    0x1400000D,
                ),
            )
        )
        print(
            '[+] VP8 not offered (test: HEVC and VP9 offered)'
            if '--vp9' in sys.argv
            else '[+] VP9 and VP8 not offered' if '--hevc' in sys.argv else '[+] HEVC, VP9 and VP8 not offered'
        )  # HEVC = numbers 6 and 7: pictures after the first one are damaged (boot #214); --hevc offers it for tests
    for f, r in ((0xAD324, 15), (0x2A6124, 6)):
        k = 0xAD450 - 0xAD324
        for off, old, new in (
            (0, 0x52800040 | r, 0x52800060 | r),
            (k, 0xD2824D91, 0xD2824D91),
            (k + 4, 0xF831681F, 0x8B110011),
            (k + 0x1C, 0xD2824E91, 0xA9007E3F),
            (k + 0x20, 0xF831681F, 0xA9017E3F),
            (k + 0x28, 0xD2824F91, 0x52800051),
            (k + 0x2C, 0xF831681F, 0xB911F411),
            (k + 0x30, 0xD2825091, NOP),
            (k + 0x34, 0xF831681F, NOP),
        ):
            o = pu.get_offset_from_rva(f + off)
            got = struct.unpack_from('<I', u, o)[0]
            assert got == old, (hex(f + off), hex(got), hex(old))
            struct.pack_into('<I', u, o, new)
    # Places where this driver version handles 618/630/635/680/690 but forgot the 650. bne(): b.ne retargeted, mz(): movz wN, #imm, lsl #16
    bne = lambda pc, to: 0x54000001 | (((to - pc) >> 2) & 0x7FFFF) << 5
    mz = lambda rd, imm: 0x52A00000 | imm << 5 | rd
    jmp = lambda pc, to: 0x14000000 | (((to - pc) >> 2) & 0x3FFFFFF)

    def P(f, old, new):
        o = pu.get_offset_from_rva(f)
        got = struct.unpack_from('<I', u, o)[0]
        assert got == old, (hex(f), hex(got), hex(old))
        struct.pack_into('<I', u, o, new)

    for cfg, r3, r680, wr, blk, fin, fend, fmov, ccu, cend, cmov, cc, cskip in (  # native arm64 copy, arm64ec copy
        (0xA1BD0, 14, 3, 6, 0xA1C70, 0xA15B0, 0xA15F4, 0xA15E0, 0x81B44, 0x81B5C, 0x81B50, 0xBFF18, 0xBFF70),
        (0x265D44, 7, 1, 4, 0x265DE8, 0x265710, 0x265754, 0x265740, 0x29F254, 0x29F26C, 0x29F260, 0x2CFFD8, 0x2D0030),
    ):
        P(cfg, 0x6B00001F | r680 << 16 | r3 << 5, 0x52800060 | wr)
        P(
            cfg + 4, 0x54000000 | ((blk - cfg - 4) >> 2) << 5, mz(8, 0) & ~0x200000 | 960 << 5
        )  # feature block of the 680 with 3 render units
        # the largest tile width must be a multiple of 96 on the 650: the driver steps down from it (1024 gave 544-wide tiles, GPU hang in the binning pass)
        P(cfg + 8, 0x6B00001F | (4 if r3 == 14 else 2) << 16 | r3 << 5, 0xB9005808 | (13 if r3 == 14 else 15) << 5)
        P(cfg + 12, bne(cfg + 12, 0xA1CAC if r3 == 14 else 0x265E24), jmp(cfg + 12, blk))
        P(fin, bne(fin, fend), bne(fin, fmov))
        P(fmov, mz(12, 4), mz(12, 3))  # colour/depth cache space taken off the GMEM: 3 x 64 KB
        P(ccu, bne(ccu, cend), bne(ccu, cmov))
        P(cmov, mz(8, 4), mz(8, 3))  # same in the RB_CCU_CNTL builder
        P(cc, bne(cc, cskip), NOP)
        P(
            cc + 4, mz(8, 0x609), mz(8, 0x605)
        )  # shader compiler target 0x6050000 (was left unset: no shaders, GPU read address 0)
    # Per-chip hardware workaround list: the 650 has none in this driver, so every draw ran with generic values (GPU hang in Edge). The unused 690 entry becomes the 650's:
    # its flags give SP_CHICKEN 0x1400 and SP_DBG 0x01200000 (what the driver's own 650 blit code uses); flag 1.22 adds RB_DBG 0x04100000; TPL1 and VPC are set where they are written
    for wl, tpl, vpc in ((0xA26F0, (0x7B8B0, 0xA400C), 0x7B690), (0x2A8C90, (0x298B28, 0x2AA5AC), 0x298908)):
        P(wl, 0x52805649, 0x52805149)
        P(wl + 0x10, 0x52800149, 0x52800289)
        P(wl + 0x14, 0x72A05649, 0x72A05149)  # chip 0x2B2 rev 0xA -> chip 0x28A rev 0x14
        P(wl + 0x58, 0x32030109, 0x32030909)
        P(wl + 0x68, 0x32020109, 0x320A0109)  # flags 1.29+1.30+1.31 in one go, freed slot sets 1.22
        for a_ in tpl:
            P(a_ + 4, 0x32060 << 12 | 0x10A, 0x72A0200A)
            struct.pack_into(
                '<I', u, pu.get_offset_from_rva(a_), 0x5290000A
            )  # TPL1_DBG_ECO |= 0x04000000 -> = 0x01008000
        P(vpc, 0x2A1F03E9, 0x52A04009)  # VPC_DBG_ECO 0 -> 0x02000000
    # Tile memory: the driver picks the colour/depth cache size per frame. If no draw uses depth it only checks that the COLOUR cache starts after the tile's buffers, although a depth buffer can still lie
    # there: Minecraft had depth at 0x80000-0xFF800 and the depth cache at 0xF0000 (62 KB overlap) and the GPU stopped with a busy CCU. Always use the check that includes the depth cache.
    # Enter at the "mov xN, #0x7C50" (address of the setting) and make the branch after it unconditional. (5559 jumped past that mov: dwm, SearchHost and Minecraft crashed.)
    for r, no, mv, br, to in (
        (0xA6810, 0xA6848, 0xA684C, 0xA6854, 0xA68A4),
        (0x2AD540, 0x2AD578, 0x2AD57C, 0x2AD584, 0x2AD5D4),
    ):
        P(r, 0x3728000A | ((no - r) >> 2) << 5, jmp(r, mv))
        P(br, 0x54000001 | ((to - br) >> 2) << 5, jmp(br, to))
    print('[+] D3D11 arm64: depth cache never overlaps the tile buffers')
    # Tile memory: every colour/depth buffer must start at a multiple of 0x3000 (8 x 96 x 16 bytes, same rule as Mesa for 3 render units). Qualcomm rounds with a mask, so only to powers of two (0x1000):
    # depth at 0x80000 stopped the GPU in the second tile (Minecraft, gputest), 0x84000 (Aquarium) worked. The function (w2..w5 = factors, x1 = 10 x 32-byte entries, x6 = offsets out, w0 = total) is replaced by a loop
    # that only uses x0 and x8-x12, like the original.
    lay = (
        0x1B037C48,
        0x1B047D08,
        0x1B057D08,
        0xD2800009,
        0x52800000,
        0x8B09142A,
        0xF940054B,
        0xB400016B,
        0xB82978C0,
        0xB940014A,
        0x5285FFEB,
        0x1B0A2D0B,
        0x530C7D6B,
        0x5295556C,
        0x1B0C7D6B,
        0x53117D6B,
        0x0B0B056B,
        0x0B0B3000,
        0x91000529,
        0xF100293F,
        0x54FFFE23,
        0xD65F03C0,
    )
    for f, first, last in ((0x32FF0, 0xAA0003EE, 0xD65F03C0), (0x254568, 0xAA0003E7, 0xD65F03C0)):
        o = pu.get_offset_from_rva(f)
        end = pu.get_offset_from_rva(f + 0x284)
        assert struct.unpack_from('<I', u, o)[0] == first and struct.unpack_from('<I', u, end)[0] == last, hex(f)
        struct.pack_into(f'<{len(lay)}I', u, o, *lay)
    print('[+] D3D11 arm64: tile buffers start at multiples of 0x3000')
    # Tile width: multiples of 96 pixels (3 render units x 32), the driver used 32. 480 (Minecraft) and 384 (Aquarium) fitted by luck, 416 (800x600 window) stopped the GPU.
    r_ = lambda op, d, n, m: op | m << 16 | n << 5 | d
    add_ = lambda d, n, m: r_(0x0B000000, d, n, m)
    udiv_ = lambda d, n, m: r_(0x1AC00800, d, n, m)
    mul_ = lambda d, n, m: r_(0x1B007C00, d, n, m)
    sub1 = lambda d, n: 0x51000400 | n << 5 | d
    ldr20 = lambda d, n: 0xB9402000 | n << 5 | d
    neg_ = lambda d, m: 0x4B0003E0 | m << 16 | d
    and_ = lambda d, n, m: r_(0x0A000000, d, n, m)
    str_ = lambda t, n, o: 0xB9000000 | (o >> 2) << 10 | n << 5 | t
    for f, b_ in (
        (0x7F800, 15),
        (0x29CE80, 6),
    ):  # step = 3 x (32 or what the format needs), used as step and as smallest width
        P(f, 0x7100811F, 0x0B080508)
        P(f + 4, 0x52800409, str_(8, b_, 0x188))
        P(f + 8, 0x1A883128, str_(8, b_, 0x190))
        P(f + 12, str_(8, b_, 0x190), 0xD503201F)
    # first width = window width rounded up to a multiple of the step; the original mask only works for powers of two: (neg, load width, add, sub, and), step register, info register, scratch, result
    for (n0, ld, ad, su, an), st, inf, t, res in (
        ((0x332D4, 0x332E4, 0x332F4, 0x332FC, 0x33304), 27, 24, 11, 14),
        ((0x33594, 0x3359C, 0x335A8, 0x335B0, 0x335B4), 22, 24, 11, 12),
        ((0x254848, 0x254858, 0x254868, 0x254870, 0x254878), 6, 27, 11, 7),
        ((0x254AFC, 0x254B0C, 0x254B18, 0x254B20, 0x254B24), 25, 27, 11, 12),
    ):
        P(n0, neg_(10, st), ldr20(t, inf))
        P(ld, ldr20(8, inf), add_(t, t, st))
        P(ad, add_(9, 8, st), sub1(t, t))
        P(su, sub1(11, 9), udiv_(res, t, st))
        P(an, and_(res, 11, 10), mul_(res, res, st))
    print('[+] D3D11 arm64: tile width in steps of 96')
    # 5570: descriptor prefetch off (setting +0x89C). On every draw the driver counted textures, samplers and constants in 25 slots per shader stage, also when only a constant changed: 1485 -> 1240 ns CPU per draw. The GPU loads descriptors on demand instead.
    if '--prefetch' not in sys.argv:
        for r, old in ((0xD13B8, 0xB9089E80), (0xD1DE8, 0xB9089EA0), (0x2BD134, 0xB9089E60), (0x2BDB30, 0xB9089E60)):
            P(r, old, old | 31)
        # The driver still switches the setting on again later, so the four places that read it get 0 instead
        # (ldr w8, [x11, #0x89c] -> mov w8, wzr): about 13% less CPU time per draw.
        for r in (0x9ADF0, 0x9B334, 0x26B93C, 0x26BE84):
            P(r, 0xB9489D68, 0x2A1F03E8)
        print('[+] D3D11 arm64/x64: descriptor prefetch off')
    # 5590: 24-bit depth (D24S8). The driver filled and copied it with the special format 0x91; the GPU could then still apply the colour conversion of a playing video to the depth clear (1 in 6 clears wrong,
    # gpu-port/d3dtest/d24.c). Now D24 is never compressed (the driver's own rule for shader-readable depth, applied always) and is filled/copied as ordinary RGBA8 (0x30), as Mesa does for uncompressed D24.
    for a1, a2, to, reg in ((0x93248, 0x9324C, 0x9326C, 13), (0x279628, 0x27962C, 0x27964C, 15)):
        P(a1, 0x35000008 | ((to - a1) >> 2) << 5, NOP)
        P(a2, 0x34000000 | ((to - a2) >> 2) << 5 | reg, NOP)
    for r, reg in (
        (0x62CA4, 10),
        (0x6AF68, 12),
        (0xFCAC0, 0),
        (0x12B870, 0),
        (0x133490, 0),
        (0x13401C, 10),
        (0x2759C8, 12),
        (0x280AB4, 10),
        (0x2FFA48, 0),
        (0x32F208, 0),
        (0x338AB0, 0),
        (0x33963C, 10),
    ):
        P(r, 0x52801220 | reg, 0x52800600 | reg)
    print('[+] D3D11 arm64/x64: D24S8 uncompressed, filled as RGBA8')
    # LRZ (early depth test) off, as a test for the WebGL Aquarium freeze. The 650 wants GRAS_LRZ_CNTL written with CP_REG_WRITE/TRACK_LRZ (Mesa: lrz_track_quirk); this driver does that for clears only.
    # Config +0x1164 is the driver's own "LRZ off" switch: all four readers now take the "off" side (no LRZ buffer, GRAS_LRZ_CNTL = 0) and RB_LRZ_CNTL is 0. (5553 changed +0x1144 by mistake: no effect on LRZ.)
    if '--no-lrz' in sys.argv:  # 5563: LRZ on again; 19 test cases pass, hidden layers cost 4x less in tiled mode
        for r, to in (
            (0x7C4FC, 0x7C574),
            (0x7CF2C, 0x7D028),
            (0x96FF8, 0x97030),
            (0x9F35C, 0x9F390),
            (0x299874, 0x2998EC),
            (0x29A2CC, 0x29A3CC),
            (0x26812C, 0x268160),
            (0x27D4B0, 0x27D4E8),
        ):
            P(r, 0x35000008 | ((to - r) >> 2) << 5, jmp(r, to))
        for r, old in ((0x7D038, 0xB8686AA8), (0x29A3DC, None)):
            o = pu.get_offset_from_rva(r)
            got = struct.unpack_from('<I', u, o)[0]
            assert got & 0xFFE0FC1F == 0xB8606808, hex(got)
            struct.pack_into('<I', u, o, 0x52800008)
        print('[+] D3D11 arm64: LRZ off')
    pu = pefile.PE(data=bytes(u), fast_load=True)
    struct.pack_into('<I', u, pu.OPTIONAL_HEADER.get_file_offset() + 64, pu.generate_checksum())
    Path('/tmp/u.dll').write_bytes(u)
    subprocess.run(['osslsigncode', 'sign', *C, '-in', '/tmp/u.dll', '-out', '/tmp/u.signed.dll'], check=True)
    shutil.copyfile('/tmp/u.signed.dll', O / n)
    print('[+] D3D11 arm64: 3 render units')
if DISPLAY:  # D3D12 (arm64 + arm64ec copies)
    sys.path.insert(0, str(A / 'port'))
    import d3d12_650

    D12 = (
        d3d12_650.VIDEO12_ALL
        if '--d3d12all' in sys.argv
        else (
            d3d12_650.VIDEO12_HEVC
            if '--d3d12hevc' in sys.argv
            else d3d12_650.VIDEO12 if '--d3d12video' in sys.argv else d3d12_650.PATCHES
        )
    )
    if '--d3d12' not in sys.argv:
        D12 = (
            []
        )  # off since 5569: the tiled (binning) mode of the D3D12 driver writes more commands than it reserved -> GPU hang in Minecraft. Unpatched = 'not supported', programs use D3D11
    n = 'qcdx12arm64xum8280.dll'
    u = bytearray((A / 'pkg' / n).read_bytes())
    pu = pefile.PE(data=bytes(u), fast_load=True)
    for r, old, new, _ in D12:
        o = pu.get_offset_from_rva(r)
        got = struct.unpack_from('<I', u, o)[0]
        assert got == old, (hex(r), hex(got), hex(old))
        struct.pack_into('<I', u, o, new)
    pu = pefile.PE(data=bytes(u), fast_load=True)
    struct.pack_into('<I', u, pu.OPTIONAL_HEADER.get_file_offset() + 64, pu.generate_checksum())
    Path('/tmp/u12.dll').write_bytes(u)
    subprocess.run(['osslsigncode', 'sign', *C, '-in', '/tmp/u12.dll', '-out', '/tmp/u12.signed.dll'], check=True)
    shutil.copyfile('/tmp/u12.signed.dll', O / n)
    print('[+] D3D12 arm64/x64:', len(D12), 'patches')
if DISPLAY:  # shader compiler for 64-bit programs (arm64 + arm64ec copies, used by D3D11 and D3D12)
    from compiler_650 import PATCHES as CC

    n = 'qcdxarm64xcompiler8280.dll'
    u = bytearray((A / 'pkg' / n).read_bytes())
    pu = pefile.PE(data=bytes(u), fast_load=True)
    for r, old, new, _ in CC:
        o = pu.get_offset_from_rva(r)
        got = struct.unpack_from('<I', u, o)[0]
        assert got == old, (hex(r), hex(got), hex(old))
        struct.pack_into('<I', u, o, new)
    pu = pefile.PE(data=bytes(u), fast_load=True)
    struct.pack_into('<I', u, pu.OPTIONAL_HEADER.get_file_offset() + 64, pu.generate_checksum())
    Path('/tmp/ucc.dll').write_bytes(u)
    subprocess.run(['osslsigncode', 'sign', *C, '-in', '/tmp/ucc.dll', '-out', '/tmp/ucc.signed.dll'], check=True)
    shutil.copyfile('/tmp/ucc.signed.dll', O / n)
    print('[+] shader compiler:', len(CC), 'patches')
# hardware H.264 encoder plugin: its copy of a plain-memory picture ignores the surface layout the video firmware needs (rows of 1536 bytes, colour part after 736 rows). Only with --hwenc.
for MFT_, ARCH_ in [(f'qcvidenc{a}mfth{c}8280.dll', t) for c in ('264', 'evc') for a, t in (('arm64x', 'aarch64'), ('x86', 'i686'), ('', 'thumbv7'))]:
    shutil.copy2(A / 'pkg' / MFT_, O / MFT_)
    if '--hwenc' not in sys.argv:
        continue
    V_ = R / 'gpu-port/vidbridge'
    S_ = {'aarch64': 'mftcopy.s', 'i686': 'mftcopy-x86.s', 'thumbv7': 'mftcopy-arm32.s'}[ARCH_]
    subprocess.run(['clang', f'--target={ARCH_}-pc-windows-msvc', '-c', str(V_ / S_), '-o', '/tmp/mftcopy.obj'], check=True)
    subprocess.run([sys.executable, str(V_ / 'patch-mftenc.py'), str(A / 'pkg' / MFT_), '/tmp/m.dll', '/tmp/mftcopy.obj'], check=True)
    pm_ = pefile.PE(data=Path('/tmp/m.dll').read_bytes(), fast_load=True)
    m_ = bytearray(Path('/tmp/m.dll').read_bytes())
    struct.pack_into('<I', m_, pm_.OPTIONAL_HEADER.get_file_offset() + 64, pm_.generate_checksum())
    Path('/tmp/m.dll').write_bytes(m_)
    Path('/tmp/m.signed.dll').unlink(missing_ok=True)
    subprocess.run(['osslsigncode', 'sign', *C, '-in', '/tmp/m.dll', '-out', '/tmp/m.signed.dll'], check=True)
    shutil.copyfile('/tmp/m.signed.dll', O / MFT_)
    print('[+] encoder plugin patched:', MFT_)
# video firmware: this phone's own signed image (modem partition, joined by gpu-port/firmware/join_mdt.py); the 8280 one is not signed for it. Without --video the stock file stays (unused).
shutil.copy2(
    R / 'gpu-port/firmware/venus-umi/venus.mbn' if '--video' in sys.argv else A / 'pkg/qcvss8280.mbn',
    O / 'qcvss8280.mbn',
)
t = (A / 'pkg/qcdx8280.inf').read_bytes().decode('utf-16')
old = 'DriverVer = 07/20/2025,30.0.4375.5527'
assert t.count(old) == 1
# dxgkrnl treats every ACPI *Display*-class adapter as the POST device and refuses it without display support (0xC01E0004); this class is exempt.
CL = 'Class       = Display\r\nClassGUID   = {4d36e968-e325-11ce-bfc1-08002be10318}'
if CL not in t:
    CL = CL.replace('\r\n', '\n')
assert t.count(CL) == 1
t = (
    t
    if DISPLAY
    else t.replace(
        CL,
        CL.replace('= Display', '= ComputeAccelerator').replace(
            '4d36e968-e325-11ce-bfc1-08002be10318', 'f01a9d53-3ff6-48d2-9f97-c8a7004be10c'
        ),
    )
)
assert '0x00300000' in t
t = t.replace('0x00300000', '0x00120000')  # GmemSize: A650 has 1152 KB
import re

for k_ in (
    'QC_Device_Umi',
    'QC_Device',
    'QC_Device_Gen3',
    'ServiceName',
):  # the name shown by Windows (chosen by the user)
    t, n_ = re.subn(rf'(?m)^({k_}[ \t]*=[ \t]*)"[^"\r\n]*"', r'\1"Qualcomm(R) Adreno(TM) 650 Mobile GPU"', t)
    assert n_ == 1, (k_, n_)
if '--video' in sys.argv:  # without --hwenc no hardware encoder is offered; with it all six (their plugins are patched above)
    G264_, G265_ = '7790ee16-08e3-426d-aada-f96774308ea1', '5aaffe75-4ea4-424c-89e3-4a1e3f9a570d'
    off_ = [('', G264_), ('', G265_), ('WowAA32Node\\', G264_), ('WowAA32Node\\', G265_), ('Wow6432Node\\', G264_), ('Wow6432Node\\', G265_)]
    if '--hwenc' in sys.argv:
        off_ = []  # all six are patched: H.264 and H.265 for 64-bit, x86 and ARM32 programs

    def drop_(l):
        k_ = l.lower().replace(' ', '')
        if not (k_.startswith('hklm') and 'mediafoundation\\transforms' in k_):
            return False
        v_ = next((v for v in ('wowaa32node\\', 'wow6432node\\') if v in k_), '')
        return any(v_ == v.lower() and g in k_ for v, g in off_)

    if off_:
        L_ = t.splitlines(keepends=True)
        keep_ = [l for l in L_ if not drop_(l)]
        assert len(L_) - len(keep_) == 6 * len(off_), (len(L_) - len(keep_), len(off_))
        t = ''.join(keep_)
        t, n_ = re.subn(
            r'(?m)^(AddReg[ \t]*=[^\r\n]*QCDX_MftRegistration[^\r\n]*)(\r?\n)', r'\1\2DelReg       = QCDX_NoHwEncoders\2', t
        )
        assert n_ == 3, n_
        t = t.replace(
            '[QCDX_MftRegistration]',
            '[QCDX_NoHwEncoders]\r\n'
            + ''.join(
                f'HKLM, SOFTWARE\\Classes\\{v}MediaFoundation\\Transforms\\{c_}{g}\r\n'
                for v, g in off_
                for c_ in ('Categories\\f79eac7d-e545-4387-bdee-d647d7bde42a\\', '')
            )
            + '\r\n[QCDX_MftRegistration]',
            1,
        )
    print('[+] hardware encoders not offered:', len(off_), 'of 6')
if (
    '--merged' in sys.argv
):  # settings that used to be made by hand on the phone: start guard value, and the GPU security firmware that the driver reads from System32\\drivers

    def once(a_, b_):
        global t
        assert t.count(a_) == 1, (t.count(a_), a_)
        t = t.replace(a_, b_)

    Z = ('a650_zap.mdt', 'a650_zap.b00', 'a650_zap.b01', 'a650_zap.b02')
    for z in Z:
        shutil.copy2(R / 'gpu-port/firmware' / z, O / z)
    once(
        'ServiceBinary = %13%\\qcdxkm8280.sys',
        'ServiceBinary = %13%\\qcdxkm8280.sys\r\nAddReg        = QCDX_UmiService',
    )
    once(
        'QCDX.Files.NTarm_10_3, QCDX.Files.NTarm_13_base',
        'QCDX.Files.NTarm_10_3, QCDX.Files.NTarm_13_base, QCDX.Files.Zap',
    )
    once('[DestinationDirs]\r\n', '[DestinationDirs]\r\nQCDX.Files.Zap = 12\r\n')
    once('[SourceDisksFiles]\r\n', '[SourceDisksFiles]\r\n' + ''.join(f'{z} = 0,,\r\n' for z in Z))
    t = (
        t.rstrip()
        + '\r\n\r\n[QCDX_UmiService]\r\nHKR,, UmiFailedStarts, %REG_DWORD%, 0\r\n\r\n[QCDX.Files.Zap]\r\n'
        + ''.join(z + '\r\n' for z in Z)
    )
# 32-bit programs: Windows only loads a 32-bit GPU driver that is listed here. The copies made for the Adreno 690 send draws with empty shaders to the
# 650, which stops the GPU. --wow adds the adapted D3D11 and D3D12 copies (wow32_650.py) and lists them; without it Windows draws these programs on the processor.
# x86 programs get the CHPE copy (ARM64 instructions inside).
if '--wow' in sys.argv:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import apply32

    apply32.write(A / 'extracted', O, C)
    for v, cpu in (('UserModeDriverNameWow', 'chpe'), ('UserModeDriverNameWow2', 'arm32')):
        names = ', '.join(rf'%13%\\qcdx{d}{cpu}um8280.dll' for d in (11, 11, 12))
        t, n_ = re.subn(rf'(?m)^HKR,, {v},[^\r\n]*', f'HKR,, {v}, %REG_MULTI_SZ%, <>, {names}', t)
        assert n_ == 1, (v, n_)
else:  # an update must also remove the entries of older versions
    gone = ('UserModeDriverNameWow', 'UserModeDriverNameWow2')
    for v in gone:
        t, n_ = re.subn(rf'(?m)^HKR,, {v},[^\r\n]*\r?\n', '', t)
        assert n_ == 1, (v, n_)
    t, n_ = re.subn(
        r'(?m)^(AddReg[ \t]*=[^\r\n]*QCDX_SoftwareDeviceSettings[^\r\n]*)(\r?\n)', r'\1\2DelReg       = QCDX_No32BitDriver\2', t
    )
    assert n_ == 3, n_
    t = t.rstrip() + '\r\n\r\n[QCDX_No32BitDriver]\r\n' + ''.join(f'HKR,, {v}\r\n' for v in gone)
# qcdxwsaum.img (146 MB) only served Android apps inside Windows, which Microsoft discontinued: without it nothing has to be unpacked
t = re.sub(r'(?m)^qcdxwsaum\.img[^\r\n]*\r?\n', '', t)
(O / 'qcdxwsaum.img').unlink(missing_ok=True)
(O / 'qcdx8280.inf').write_bytes(
    b'\xff\xfe' + t.lstrip('\ufeff').replace(old, f'DriverVer = 12/25/2026,30.0.4375.{rev}').encode('utf-16le')
)
files = sorted(p.name for p in O.iterdir() if p.suffix.lower() != '.cat')
subprocess.run(
    [
        str(R / 'tools/generate-cat-file/gencat.sh'),
        '-o',
        '/tmp/k.cat',
        '-h',
        'ACPI\\VEN_QCOM&DEV_253A,ACPI\\VEN_QCOM&DEV_253A&SUBSYS_MTP08250',
        '-O',
        '_v100_ARM64',
        '-A',
        '2:10.0',
        *files,
    ],
    cwd=O,
    check=True,
)
subprocess.run(['osslsigncode', 'sign', *C, '-in', '/tmp/k.cat', '-out', '/tmp/k.signed.cat'], check=True)
shutil.copyfile('/tmp/k.signed.cat', O / 'qcdx8280.cat')
print('OK', len(files), 'files')
