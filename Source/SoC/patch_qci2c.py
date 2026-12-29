"""patch_qci2c.py <dir>: repairs the DMA (GPI) mode of qci2c8250 1.0.2100.0, which Qualcomm's INF never uses. After a channel command the driver takes a free lock (returns at once) and expects the answer to be
there already, about 3 us after the command; measured on the Mi 10 (2026-12-27): the DMA engine answers after 35-90 us. Start-up then fails, and the error path frees the same buffers twice (BSOD 0x13A/0x11).
Three conditional branches become unconditional: +0xAC60 always wait in the driver's own loop (every 10 us, at most 0.4 s) until the interrupt has delivered the answer; +0xA064 and +0x9F04 do not release the lock nobody took.
Then the callback that gets the buffer list (+0xCDB0) reads the length and flags of the segment as if they were the device handle and hands them to WDF (BSOD 0xD1 on the first transfer). Newer Qualcomm versions
(1.0.4056 and later) keep the handle in the segment; here the callback gets it from its first argument, the device object, with WdfWdmDeviceGetWdfDeviceHandle. For that
the request for the list (+0xCBC8) has to name the driver's own device object (WdfDeviceWdmGetDeviceObject) and no longer the bus device below it. The added code takes the place of two trace messages.
Last, two flags in the commands for the DMA engine that newer versions and Linux set correctly: a read (+0xB0A0) needs the link bit 11 to the receive channel, and the last data element (+0xB7B8) must not be chained
to a next one; without them a read never ends.
The clean-up function (+0xA9E0) used an empty pointer (BSOD 0x7E when the driver is updated or the device stopped) and freed memory of running channels: replaced by qci2c_stop.bin, source qci2c_stop.S
(clang --target=aarch64-linux-gnu -c, bytes from 0xA9E0 on), which does what the newer versions do.
FIFO mode (vibration) does not run through any of these places."""

import sys, struct, glob, re, os

p = sys.argv[1] + '/qci2c8250.sys'
b = bytearray(open(p, 'rb').read())
e = struct.unpack_from('<I', b, 0x3C)[0]
va, rs, ro = struct.unpack_from('<III', b, e + 24 + struct.unpack_from('<H', b, e + 20)[0] + 12)
assert va == 0x1000
for at, to in ((0xAC60, 0xAC74), (0xA064, 0xA078), (0x9F04, 0x9F18)):
    i = ro + at - va
    w = struct.unpack_from('<I', b, i)[0]
    assert w == 0x54000001 | ((to - at) // 4) << 5, hex(w)
    struct.pack_into('<I', b, i, 0x14000000 | (to - at) // 4)


def put(at, was, words):
    i = ro + at - va
    assert struct.unpack_from('<I', b, i)[0] == was, hex(at)
    struct.pack_into('<%dI' % len(words), b, i, *words)


bl = lambda a, t, op=0x94000000: op | ((t - a) // 4 & 0x3FFFFFF)
ldr = lambda t, n, off: 0xF9400000 | off // 8 << 10 | n << 5 | t
adrp = (
    lambda r, a, t: 0x90000000 | (((t >> 12) - (a >> 12)) & 3) << 29 | (((t >> 12) - (a >> 12)) >> 2 & 0x7FFFF) << 5 | r
)
mov = lambda d, m: 0xAA0003E0 | m << 16 | d
put(0xCDE0, 0x52800016, [bl(0xCDE0, 0xCEA8)])  # mov w22, #0 -> call the added code (which also does this)
put(0xCE08, ldr(1, 24, 8), [mov(1, 21)])  # handle = result of the added code instead of [segment + 8]
put(
    0xCEA4,
    adrp(10, 0xCEA4, 0xF000),
    [
        bl(0xCEA4, 0xCEE0, 0x14000000),  # skip the trace message; its 14 instructions:
        mov(23, 30),
        mov(1, 0),
        ldr(19, 8, 30 * 8),
        adrp(9, 0xCEB4, 0xE000),
        ldr(8, 9, 240),
        mov(15, 19),
        0xD63F0100,  # function 30, control flow check
        adrp(8, 0xCEC4, 0xF000),
        ldr(0, 8, 1096),
        0xD63F0260,
        mov(21, 0),
        ldr(8, 26, 1048),
        0x52800016,
        0xD65F02E0,
    ],
)  # call it; handle to x21; ret x23
put(
    0xCC2C,
    adrp(8, 0xCC2C, 0xF000),
    [
        ldr(25, 26, 184),
        ldr(8, 22, 1048),
        ldr(19, 8, 31 * 8),
        adrp(8, 0xCC38, 0xE000),
        ldr(8, 8, 240),
        mov(15, 19),
        0xD63F0100,
        ldr(0, 23, 1096),
        mov(1, 20),
        0xD63F0260,
        mov(26, 0),
        bl(0xCC58, 0xCC6C, 0x14000000),
    ],
)
put(0xCC70, ldr(25, 26, 184), [0xD503201F])  # x25 is already loaded, x26 is now the device object
put(0xCD0C, ldr(1, 26, 8), [mov(1, 26)])
put(
    0xB334,
    0x394053E8,
    [
        0x394053E8,
        0x53175909,
        0x394057E8,
        0x2A082129,
        0x394043E8,
        0x2A080129,
        0xB9403FE8,
        0x7100011F,
        0x1A9F07E8,
        0x2A082D29,
        0x320B0129,
    ]
    + [0xD503201F] * 3,
)
put(0xB7B8, 0x100201, [0x100200])
stop = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'qci2c_stop.bin'), 'rb').read()
assert 0 < len(stop) <= 0xAB9C - 0xA9E0
put(0xA9E0, 0xA9BE53F3, struct.unpack('<%dI' % (len(stop) // 4), stop))
open(p, 'wb').write(b)
f = glob.glob(sys.argv[1] + '/*.inf')[0]
r = open(f, 'rb').read()
c = 'utf-16' if r[:2] in (b'\xff\xfe', b'\xfe\xff') else 'latin1'
t = r.decode(c)
t, n = re.subn(r'(DriverVer\s*=\s*)[^\r\n;]+', r'\g<1>12/27/2026,1.0.2100.4', t)
assert n == 1
open(f, 'wb').write(t.encode(c))
print('qci2c: DMA start-up repaired (3 branches) buffer list callback, command flags, clean-up')
