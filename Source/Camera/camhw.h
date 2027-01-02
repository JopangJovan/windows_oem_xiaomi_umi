/*
 * Camera hardware of the Xiaomi Mi 10: main sensor S5KHMX, ultrawide sensor OV13B10 and front sensor S5K3T2. Our own code, not made or
 * supported by Qualcomm. Wiring from the running Android system (live device tree, qcom,cam-sensor@1, @3 and @2). Data
 * path for both: sensor RAW10 -> CSIPHY -> CSID lite0 (RDI0) -> IFE lite0 bus writer -> memory, register use as in the
 * phone's Android camera kernel. One camera at a time. The camera clocks, PLL0 and the SMMU entry come from the boot
 * image (UmiCamDxe, UmiBusDxe); nothing is touched if one of them is missing. Included by qccamavs8250.c.
 */
#include "ov13b10_tables.h"
#include "s5k3t2_tables.h"
#include "s5khmx_tables.h"
#include "gc02m1_tables.h"
#include "tuning.h"

#define IOCTL_SPMI_READ  0x85B5240Cu
#define IOCTL_SPMI_WRITE 0x85B52410u
typedef struct { ULONG Priority, Address, Length; UCHAR Data[4]; } SPMI_REQ;

#define CAMCC_PHYS  0x0AD00000ULL
#define CCI0_PHYS   0x0AC4F000ULL
#define CCI1_PHYS   0x0AC50000ULL
#define TLMM_NORTH  0x0F900000ULL
#define TLMM_SOUTH  0x0F500000ULL
#define CMD_DB_PHYS 0x80860000ULL
#define CMD_DB_SIZE 0x20000u
#define RSC_PHYS    0x18220000ULL

#define RSC_TCS(n)   (0xD00u + 672u * (n))
#define TCS          7u /* shared with umi-audio and umi-sensors: used only when idle */

/* the control bus has two masters; we use queue 1 of the one the sensor hangs on */
#define IRQ_RESET_DONE 0x01000000u
struct cci_master {
    ULONG n, exec, words, load, rd_done, wr_report, errors, nack, reset, read_data, read_level, timing;
};
static const struct cci_master cci_m0 = {0, 0x400, 0x404, 0x410, 0x00000001, 0x00000100, 0x18000EE6, 0x18000000, 0x3F1, 0x118, 0x11C, 0x100};
static const struct cci_master cci_m1 = {1, 0x600, 0x604, 0x610, 0x00001000, 0x00100000, 0x60EE6000, 0x60000000, 0x3F001, 0x218, 0x21C, 0x200};

/* --- the sensors --- */
#define RESET_PIN 3 /* the ultrawide's reset pin: index in the connection list */
struct sensor {
    const char *name;
    ULONG sid;                              /* 7 bit bus address */
    ULONGLONG cci;                          /* control bus block */
    const struct cci_master *bus;           /* and its master */
    ULONG id_reg, id_len, id;
    ULONG mclk_gpio, mclk_rcg, mclk_branch; /* 19.2 MHz sensor clock */
    ULONG sda_gpio;                         /* SDA, SCL follows */
    ULONG reset_gpio;                       /* TLMM pin, or 0: the PMIC pin (connection RESET_PIN) */
    ULONGLONG reset_tile;
    ULONG switches;                         /* bit n: AVDD switch on connection n */
    const char *dvdd;                       /* PM8009 LDO of the digital core */
    ULONG dvdd_mv;
    const char *vaf;                        /* PM8009 LDO of the focus motor (2.8 V), or NULL */
    ULONG trios;                            /* C-PHY trios, or 0: D-PHY with four lanes */
    ULONGLONG phy;
    ULONG phy_number, phy_branch, timer_branch, timer_rcg;
    ULONG width, height;                    /* sensor output */
    ULONG red_x, red_y;                     /* position of red in the 2x2 color cell */
    ULONG frame_lines, fps;                 /* frame length at the mode's rate */
    ULONG field_x0, field_x1, field_y0, field_y1; /* the part of the whole sensor the mode shows, in 1/1000 */
    const struct tuning *tuning;
    ULONG max_gain;                         /* 256 = 1x */
    ULONG reset_connection;                 /* the PMIC reset pin, when reset_gpio is 0 */
    ULONG byte_regs;                        /* 8 bit register addresses, sensor address to be tried from sid */
    ULONG lanes;                            /* D-PHY data lanes, 0 = 4 */
};
static const struct sensor sensor_uw = {
    .name = "OV13B10", .sid = 0x36, .cci = CCI1_PHYS, .bus = &cci_m1, .id_reg = 0x300A, .id_len = 3, .id = 0x560D42,
    .mclk_gpio = 97, .mclk_rcg = 0x5054, .mclk_branch = 0x506C, .sda_gpio = 107, .reset_gpio = 0, .switches = 7,
    .dvdd = "ldof3", .dvdd_mv = 1200,
    .phy = 0x0AC6E000ULL, .phy_number = 2, .phy_branch = 0x605C, .timer_branch = 0x6058, .timer_rcg = 0,
    .width = 4208, .height = 3120, .red_x = 1, .red_y = 1, .frame_lines = 0x0C7C, .fps = 30, .max_gain = 15 * 256,
    .field_x1 = 1000, .field_y1 = 1000, .tuning = &tuning_uw, .reset_connection = RESET_PIN,
};
static const struct sensor sensor_uw60 = {
    .name = "OV13B10", .sid = 0x36, .cci = CCI1_PHYS, .bus = &cci_m1, .id_reg = 0x300A, .id_len = 3, .id = 0x560D42,
    .mclk_gpio = 97, .mclk_rcg = 0x5054, .mclk_branch = 0x506C, .sda_gpio = 107, .reset_gpio = 0, .switches = 7,
    .dvdd = "ldof3", .dvdd_mv = 1200,
    .phy = 0x0AC6E000ULL, .phy_number = 2, .phy_branch = 0x605C, .timer_branch = 0x6058, .timer_rcg = 0,
    .width = 2104, .height = 1560, .red_x = 1, .red_y = 1, .frame_lines = 0x063E, .fps = 60, .max_gain = 15 * 256,
    .field_x1 = 1000, .field_y1 = 1000, .tuning = &tuning_uw, .reset_connection = RESET_PIN,
};
static const struct sensor sensor_front = {
    .name = "S5K3T2", .sid = 0x10, .cci = CCI1_PHYS, .bus = &cci_m0, .id_reg = 0x0000, .id_len = 2, .id = 0x3142,
    .mclk_gpio = 98, .mclk_rcg = 0x5070, .mclk_branch = 0x5088, .sda_gpio = 105, .reset_gpio = 109, .reset_tile = TLMM_NORTH, .switches = 6,
    .dvdd = "ldof4", .dvdd_mv = 1104,
    .phy = 0x0AC72000ULL, .phy_number = 4, .phy_branch = 0x609C, .timer_branch = 0x6098, .timer_rcg = 0x6080,
    .width = 2592, .height = 1940, .red_x = 1, .red_y = 0, .frame_lines = 2064, .fps = 30, .max_gain = 16 * 256,
    .field_x1 = 1000, .field_y1 = 1000, .tuning = &tuning_front,
};
/* The two 2 megapixel GC02M1 (one data lane): macro (with its own wiring in slot 0) and depth (slot 4). Their reset
   pins and the depth sensor's digital supply are PM8009 GPIO4, 2 and 1 (connections 5, 6 and 7 of the camera table).
   Colour and shading: the ultrawide's tuning (the phone has none that fits this simple pipeline). */
static const struct sensor sensor_macro = {
    .name = "GC02M1 macro", .sid = 0x37, .cci = CCI0_PHYS, .bus = &cci_m0, .id_reg = 0xF0, .id_len = 2, .id = 0x02E0,
    .mclk_gpio = 94, .mclk_rcg = 0x5000, .mclk_branch = 0x5018, .sda_gpio = 101, .reset_gpio = 0, .reset_connection = 5,
    .switches = 0x06, .dvdd = "ldof2", .dvdd_mv = 1200, .phy = 0x0AC6A000ULL, .phy_number = 0, .phy_branch = 0x601C,
    .timer_branch = 0x6018, .timer_rcg = 0x6000, .width = 1600, .height = 1200, .red_x = 0, .red_y = 0,
    .frame_lines = 1268, .fps = 30, .field_x1 = 1000, .field_y1 = 1000, .tuning = &tuning_uw, .max_gain = 5 * 256,
    .byte_regs = 1, .lanes = 1,
};
static const struct sensor sensor_depth = {
    .name = "GC02M1 depth", .sid = 0x37, .cci = CCI1_PHYS, .bus = &cci_m0, .id_reg = 0xF0, .id_len = 2, .id = 0x02E0,
    .mclk_gpio = 96, .mclk_rcg = 0x5038, .mclk_branch = 0x5050, .sda_gpio = 105, .reset_gpio = 0, .reset_connection = 6,
    .switches = 0x84, .dvdd = NULL, .phy = 0x0AC6C000ULL, .phy_number = 1, .phy_branch = 0x603C,
    .timer_branch = 0x6038, .timer_rcg = 0x6020, .width = 1600, .height = 1200, .red_x = 0, .red_y = 0,
    .frame_lines = 1275, .fps = 30, .field_x1 = 1000, .field_y1 = 1000, .tuning = &tuning_uw, .max_gain = 5 * 256,
    .byte_regs = 1, .lanes = 1,
};
/* switches 1, 2 and 4: PM8150L GPIO1, 4 and 3 (connection 4 needs the boot image's camera table with five connections) */
static const struct sensor sensor_main = {
    .name = "S5KHMX", .sid = 0x3D, .cci = CCI0_PHYS, .bus = &cci_m1, .id_reg = 0x0000, .id_len = 2, .id = 0x1AD0,
    .mclk_gpio = 95, .mclk_rcg = 0x501C, .mclk_branch = 0x5034, .sda_gpio = 103, .reset_gpio = 62,
    .reset_tile = TLMM_SOUTH, .switches = 0x16, .dvdd = "ldof1", .dvdd_mv = 1104, .vaf = "ldof6", .trios = 3,
    .phy = 0x0AC70000ULL, .phy_number = 3, .phy_branch = 0x607C, .timer_branch = 0x6078, .timer_rcg = 0x6060,
    .width = 4864, .height = 2736, .red_x = 1, .red_y = 0, .frame_lines = 2838, .fps = 30, .max_gain = 32 * 256,
    .field_x0 = 96, .field_x1 = 904, .field_y0 = 198, .field_y1 = 802, .tuning = &tuning_main,
};

struct cmd_db_slave { USHORT id, header_offset, data_offset, count, version, reserved[3]; };
struct cmd_db_header { ULONG version; UCHAR magic[4]; struct cmd_db_slave slave[8]; ULONG checksum, reserved; UCHAR data[1]; };
struct cmd_db_entry { char id[8]; ULONG priority[2]; ULONG address; USHORT length, offset; };

NTSYSAPI NTSTATUS NTAPI ZwFlushBuffersFile(HANDLE file, PIO_STATUS_BLOCK io);
static HANDLE g_log;
static void Log(const char *fmt, ...)
{
    char line[200];
    size_t n = 0;
    va_list va;
    IO_STATUS_BLOCK io;
    va_start(va, fmt);
    RtlStringCbVPrintfA(line, sizeof(line) - 2, fmt, va);
    va_end(va);
    RtlStringCbLengthA(line, sizeof(line) - 2, &n);
    line[n++] = '\r';
    line[n++] = '\n';
    if (g_log) {
        ZwWriteFile(g_log, NULL, NULL, NULL, &io, line, (ULONG)n, NULL, NULL);
        ZwFlushBuffersFile(g_log, &io); /* the last line must survive a hang */
    }
}
static void LogOpen(void)
{
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\??\\C:\\umi-haptics\\camsns.log");
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    ZwCreateFile(&g_log, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                 FILE_OPEN_IF, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
}

static ULONG rd(volatile UCHAR *b, ULONG o) { return READ_REGISTER_ULONG((volatile ULONG *)(b + o)); }
static void wr(volatile UCHAR *b, ULONG o, ULONG v) { WRITE_REGISTER_ULONG((volatile ULONG *)(b + o), v); }
static void sleep_ms(ULONG ms)
{
    LARGE_INTEGER t;
    t.QuadPart = -10000LL * ms;
    KeDelayExecutionThread(KernelMode, FALSE, &t);
}
static volatile UCHAR *map(ULONGLONG phys, ULONG size, BOOLEAN ro)
{
    PHYSICAL_ADDRESS a;
    a.QuadPart = (LONGLONG)phys;
    return (volatile UCHAR *)MmMapIoSpaceEx(a, size, ro ? PAGE_READONLY | PAGE_NOCACHE : PAGE_READWRITE | PAGE_NOCACHE);
}

/* --- regulators (RPMh) --- */
static ULONG rail_address(volatile UCHAR *db_map, const char *name)
{
    const struct cmd_db_header *db = (const struct cmd_db_header *)db_map;
    char id[8] = {0};
    if (db->magic[0] != 0xdb || db->magic[1] != 0x30 || db->magic[2] != 0x03 || db->magic[3] != 0x0c)
        return 0;
    for (ULONG i = 0; i < 8 && name[i]; i++)
        id[i] = name[i];
    for (ULONG s = 0; s < 8; s++) {
        const struct cmd_db_slave *sl = &db->slave[s];
        if (!sl->id || sl->count > 512)
            continue;
        const struct cmd_db_entry *en = (const struct cmd_db_entry *)(db->data + sl->header_offset);
        for (ULONG i = 0; i < sl->count; i++)
            if (RtlCompareMemory(en[i].id, id, 8) == 8)
                return en[i].address;
    }
    return 0;
}

/* IOVDD = PM8009 LDO7 1.8 V, DVDD = the sensor's PM8009 LDO. Register 0 voltage (mV), 4 enable, 8 mode (7 = full power) */
static BOOLEAN rails(BOOLEAN on, const struct sensor *sn)
{
    volatile UCHAR *db = map(CMD_DB_PHYS, CMD_DB_SIZE, TRUE), *rsc = map(RSC_PHYS, 0x10000, FALSE);
    BOOLEAN ok = FALSE;
    if (db && rsc) {
        ULONG l7 = rail_address(db, "ldof7"), l1 = sn->dvdd ? rail_address(db, sn->dvdd) : 0, s8 = rail_address(db, "smpc8"), l9 = rail_address(db, "ldoa9"), l5 = rail_address(db, "ldoa5"), n = 0, adr[16], val[16], done = 0, vaf = sn->vaf ? rail_address(db, sn->vaf) : 0;
        if (l7 && (l1 || !sn->dvdd)) {
            const ULONG base[2] = {l7, l1}, mv[2] = {1800, sn->dvdd_mv};
            /* the DVDD LDO is fed by PM8150A S8: switched on, never off again (other hardware shares it) */
            if (on && s8) {
                adr[n] = s8; val[n++] = 1352;
                adr[n] = s8 + 4; val[n++] = 1;
            }
            if (on && l5) { /* CSIPHY 0.9 V supply, shared as well */
                adr[n] = l5; val[n++] = 880;
                adr[n] = l5 + 4; val[n++] = 1;
            }
            if (on && l9) { /* CSIPHY supply */
                adr[n] = l9; val[n++] = 1200;
                adr[n] = l9 + 4; val[n++] = 1;
            }
            if (vaf) {
                if (on) {
                    adr[n] = vaf + 8; val[n++] = 7;
                    adr[n] = vaf; val[n++] = 2800;
                }
                adr[n] = vaf + 4; val[n++] = on;
            }
            for (ULONG r = 0; r < (sn->dvdd ? 2u : 1u); r++) {
                if (on) {
                    adr[n] = base[r] + 8; val[n++] = 7;
                    adr[n] = base[r]; val[n++] = mv[r];
                }
                adr[n] = base[r] + 4; val[n++] = on;
            }
            BOOLEAN idle = FALSE;
            for (ULONG i = 0; i < 2000 && !idle; i++) {
                idle = (rd(rsc, RSC_TCS(TCS) + 0x18) & 1) && !rd(rsc, RSC_TCS(TCS) + 0x1C);
                if (!idle)
                    KeStallExecutionProcessor(50);
            }
            if (idle) {
                wr(rsc, 0xD08, 1u << TCS);
                for (ULONG i = 0; i < n; i++) {
                    wr(rsc, RSC_TCS(TCS) + 0x30 + 20 * i, 8u | (1u << 8) | (1u << 16));
                    wr(rsc, RSC_TCS(TCS) + 0x34 + 20 * i, adr[i]);
                    wr(rsc, RSC_TCS(TCS) + 0x38 + 20 * i, val[i]);
                }
                wr(rsc, RSC_TCS(TCS) + 0x10, (1u << n) - 1);
                wr(rsc, RSC_TCS(TCS) + 0x1C, (1u << n) - 1);
                __dsb(_ARM64_BARRIER_SY);
                ULONG ctrl = rd(rsc, RSC_TCS(TCS) + 0x14) & ~((1u << 24) | (1u << 16));
                wr(rsc, RSC_TCS(TCS) + 0x14, ctrl);
                wr(rsc, RSC_TCS(TCS) + 0x14, ctrl | (1u << 16));
                wr(rsc, RSC_TCS(TCS) + 0x14, ctrl | (1u << 16) | (1u << 24));
                for (ULONG i = 0; i < 2000 && !done; i++) {
                    done = 1;
                    for (ULONG k = 0; k < n; k++)
                        done &= (rd(rsc, RSC_TCS(TCS) + 0x3C + 20 * k) >> 16) & 1;
                    if (!done)
                        KeStallExecutionProcessor(50);
                }
                wr(rsc, RSC_TCS(TCS) + 0x14, ctrl);
                wr(rsc, 0xD08, 1u << TCS);
                wr(rsc, RSC_TCS(TCS) + 0x10, 0);
                wr(rsc, RSC_TCS(TCS) + 0x1C, 0);
            }
            ok = done != 0;
            if (!done)
                Log("rails %u: idle %u done %u", on, idle, done);
        }
    }
    if (db)
        MmUnmapIoSpace((PVOID)db, CMD_DB_SIZE);
    if (rsc)
        MmUnmapIoSpace((PVOID)rsc, 0x10000);
    return ok;
}

/* --- PM8150L GPIO5, 1, 4 (AVDD switches), PM8009 GPIO3 (sensor reset), PM8150L GPIO3: one connection to qcspmi each, in _CRS order --- */
#define SWITCHES 8
static NTSTATUS spmi(HANDLE t, ULONG code, UCHAR reg, UCHAR *value)
{
    SPMI_REQ req = {0, reg, 1, {0}};
    IO_STATUS_BLOCK io;
    BOOLEAN read = code == IOCTL_SPMI_READ;
    NTSTATUS st = STATUS_UNSUCCESSFUL;
    req.Data[0] = read ? 0 : *value;
    for (int i = 0; i < 3 && st == STATUS_UNSUCCESSFUL; i++)
        st = ZwDeviceIoControlFile(t, NULL, NULL, NULL, &io, code, &req, FIELD_OFFSET(SPMI_REQ, Data) + (read ? 0 : 1),
                                   read ? value : NULL, read ? 1 : 0);
    return st;
}

static NTSTATUS avdd(HANDLE t, BOOLEAN on)
{
    UCHAR mode = 2 /* output with input buffer: the level can be read back */, src = on ? 0x80 : 0, en = 0x80, type = 0;
    NTSTATUS st = spmi(t, IOCTL_SPMI_READ, 0x04, &type);
    if (!NT_SUCCESS(st) || type != 0x10) { /* 0x10 = GPIO block */
        Log("avdd: not a GPIO block (%08x, type %02x)", st, type);
        return NT_SUCCESS(st) ? STATUS_DEVICE_CONFIGURATION_ERROR : st;
    }
    st = spmi(t, IOCTL_SPMI_WRITE, 0x44, &src);
    if (NT_SUCCESS(st))
        st = spmi(t, IOCTL_SPMI_WRITE, 0x40, &mode);
    if (NT_SUCCESS(st))
        st = spmi(t, IOCTL_SPMI_WRITE, 0x46, &en);
    if (!NT_SUCCESS(st))
        Log("avdd %u: %08x", on, st);
    return st;
}

/* --- camera control bus --- */
static BOOLEAN cci_wait(volatile UCHAR *cci, ULONG want, ULONG errors, ULONG *seen)
{
    ULONG s = 0;
    for (ULONG i = 0; i < 100; i++) {
        s |= rd(cci, 0xC0C);
        if (s & (want | errors))
            break;
        sleep_ms(1);
    }
    wr(cci, 0xC08, s);
    wr(cci, 0xC00, 1);
    if (seen)
        *seen = s;
    return (s & want) && !(s & errors);
}

static void cci_setup(volatile UCHAR *cci, const struct cci_master *m)
{
    wr(cci, 0xC04, 0x7fff7ff7);
    wr(cci, 0xC08, 0x7fff7ff7);
    wr(cci, 0xC00, 1);
    wr(cci, 0x004, 0x0f73f3f7);
    Log("cci: version %08x, reset %u", rd(cci, 0), cci_wait(cci, IRQ_RESET_DONE, 0, NULL));
    wr(cci, 0xC04, 0x7fff7ff7);
    /* 100 kHz timing of the device tree (made for a 37.5 MHz bus clock, so slower at 19.2 MHz) */
    wr(cci, m->timing + 0x00, (201u << 16) | 174);
    wr(cci, m->timing + 0x04, (204u << 16) | 231);
    wr(cci, m->timing + 0x08, (22u << 16) | 162);
    wr(cci, m->timing + 0x0C, 227);
    wr(cci, m->timing + 0x10, (6u << 4) | 3);
    wr(cci, m->timing + 0x20, 0x30);
}

static void cci_start_queue(volatile UCHAR *cci, const struct sensor *sn)
{
    const struct cci_master *m = sn->bus;
    wr(cci, m->exec, rd(cci, m->words));
    wr(cci, 0x008, 1u << (2 * m->n + 1));
}

static void cci_recover(volatile UCHAR *cci, const struct sensor *sn)
{
    wr(cci, 0x004, sn->bus->reset);
    cci_wait(cci, IRQ_RESET_DONE, 0, NULL);
}

/* reads len bytes (1..3) at a 16 bit register address */
static BOOLEAN cci_read(volatile UCHAR *cci, const struct sensor *sn, ULONG reg, ULONG len, ULONG *value)
{
    const struct cci_master *m = sn->bus;
    ULONG seen = 0, v = 0, got = 0;
    wr(cci, m->load, 1u | (sn->sid << 4) | (3u << 16));                        /* set address, 3 retries */
    wr(cci, m->load, 6u);                                                      /* lock */
    wr(cci, m->load, sn->byte_regs ? 11u | (1u << 4) | ((reg & 0xFF) << 8)
                                  : 11u | (2u << 4) | ((reg >> 8) << 8) | ((reg & 0xFF) << 16)); /* write the register address */
    wr(cci, m->load, 10u | (len << 4));                                        /* read */
    wr(cci, m->load, 7u);                                                      /* unlock */
    cci_start_queue(cci, sn);
    if (!cci_wait(cci, m->rd_done, m->errors, &seen)) {
        Log("cci: address %02x no answer, status %08x", sn->sid, seen);
        cci_recover(cci, sn);
        return FALSE;
    }
    ULONG words = rd(cci, m->read_level);
    for (ULONG w = 0; w < words && w < 2; w++) {
        ULONG d = rd(cci, m->read_data);
        for (ULONG i = w ? 0 : 1; i < 4 && got < len; i++, got++) /* the first byte is not data */
            v = (v << 8) | ((d >> (8 * i)) & 0xFF);
    }
    *value = v;
    return got == len;
}

/* writes a value of 1 or 2 bytes */
static BOOLEAN cci_write(volatile UCHAR *cci, const struct sensor *sn, ULONG reg, ULONG value, ULONG len)
{
    const struct cci_master *m = sn->bus;
    ULONG seen = 0;
    wr(cci, m->load, 1u | (sn->sid << 4) | (3u << 16));
    wr(cci, m->load, 6u); /* lock */
    if (sn->byte_regs) { /* one address byte, one value */
        wr(cci, m->load, 9u | (2u << 4) | ((reg & 0xFF) << 8) | ((value & 0xFF) << 16));
    } else {
        ULONG first = 9u | ((2u + len) << 4) | ((reg >> 8) << 8) | ((reg & 0xFF) << 16);
        wr(cci, m->load, first | (((len == 2 ? value >> 8 : value) & 0xFF) << 24));
        if (len == 2)
            wr(cci, m->load, value & 0xFF);
    }
    wr(cci, m->load, 7u); /* unlock */
    wr(cci, m->load, 8u | (1u << 8)); /* report */
    cci_start_queue(cci, sn);
    if (cci_wait(cci, m->wr_report, m->errors, &seen))
        return TRUE;
    Log("cci: write %04x = %x failed, status %08x", reg, value, seen);
    cci_recover(cci, sn);
    return FALSE;
}

#define CSID_PHYS    0x0ACD9200ULL /* lite0 */
#define VFE_PHYS     0x0ACD9000ULL /* lite0; its bus writer starts at +0x1A00, above the CSID's first page */
#define SMMU_PHYS    0x15000000ULL
#define CAMERA_SMR   (0x80000000u | (0x0400u << 16) | 0x0800u) /* the first camera entry of UmiBusDxe */

#define BUFFER_BYTES 0x1000000u /* the larger frame (4208x3120) takes 16.4 MB */
#define LINE_STRIDE(w) (((w) * 10u / 8u + 15u) & ~15u) /* RAW10; the writer pads lines to 16 bytes */

/* --- focus motor of the main camera (on the sensor's bus): register 2 = 0 active, 0x40 standby; register 0 = lens
 * position, 16 bit. Values as the Android camera sends them. --- */
#define FOCUS_SID 0x0Cu
#define FOCUS_MAX 0xFFF0u
static BOOLEAN focus_write(volatile UCHAR *cci, const struct sensor *sn, ULONG reg, ULONG value, ULONG len)
{
    const struct cci_master *m = sn->bus;
    ULONG seen = 0, word = 9u | ((1u + len) << 4) | (reg << 8);
    word |= len == 2 ? (((value >> 8) & 0xFF) << 16) | ((value & 0xFF) << 24) : (value & 0xFF) << 16;
    wr(cci, m->load, 1u | (FOCUS_SID << 4) | (3u << 16));
    wr(cci, m->load, 6u);
    wr(cci, m->load, word);
    wr(cci, m->load, 7u);
    wr(cci, m->load, 8u | (1u << 8));
    cci_start_queue(cci, sn);
    if (cci_wait(cci, m->wr_report, m->errors, &seen))
        return TRUE;
    Log("focus: write %02x = %x failed, status %08x", reg, value, seen);
    cci_recover(cci, sn);
    return FALSE;
}

static BOOLEAN sensor_setup(volatile UCHAR *cci, const struct sensor *sn)
{
    if (sn->byte_regs) {
        const struct reg *t = sn->cci == CCI0_PHYS ? gc02m1_macro : gc02m1_depth;
        ULONG n = sn->cci == CCI0_PHYS ? RTL_NUMBER_OF(gc02m1_macro) : RTL_NUMBER_OF(gc02m1_depth);
        for (ULONG i = 0; i < n; i++)
            if (!cci_write(cci, sn, t[i].a, t[i].v, 1))
                return FALSE;
        return TRUE;
    }
    if (sn->id == sensor_uw.id) {
        BOOLEAN fast = sn->fps == 60;
        const struct reg *t[2] = {sensor_init, fast ? sensor_2104x1560 : sensor_4208x3120};
        const ULONG n[2] = {RTL_NUMBER_OF(sensor_init), fast ? RTL_NUMBER_OF(sensor_2104x1560) : RTL_NUMBER_OF(sensor_4208x3120)};
        for (ULONG k = 0; k < 2; k++)
            for (ULONG i = 0; i < n[k]; i++) {
                if (!cci_write(cci, sn, t[k][i].a, t[k][i].v, 1))
                    return FALSE;
                if (t[k][i].a == 0x0103) /* software reset */
                    sleep_ms(5);
            }
    } else {
        BOOLEAN main = sn == &sensor_main;
        const struct reg16 *t[2] = {main ? s5khmx_init : s5k3t2_init, main ? s5khmx_4864x2736 : s5k3t2_2592x1940};
        const ULONG n[2] = {main ? RTL_NUMBER_OF(s5khmx_init) : RTL_NUMBER_OF(s5k3t2_init),
                            main ? RTL_NUMBER_OF(s5khmx_4864x2736) : RTL_NUMBER_OF(s5k3t2_2592x1940)};
        for (ULONG k = 0; k < 2; k++)
            for (ULONG i = 0; i < n[k]; i++) {
                if (!cci_write(cci, sn, t[k][i].a, t[k][i].v, 2))
                    return FALSE;
                if (t[k][i].a == 0x6010) /* software reset */
                    sleep_ms(10);
            }
    }
    return TRUE;
}

/* does the SMMU let the camera's streams through? (made by UmiCamDxe) */
static BOOLEAN smmu_entry(void)
{
    volatile UCHAR *s = map(SMMU_PHYS, 0x1000, TRUE);
    BOOLEAN found = FALSE;
    if (!s)
        return FALSE;
    ULONG n = rd(s, 0x20) & 0xFF;
    for (ULONG i = 0; i < n && i < 128; i++) {
        ULONG smr = rd(s, 0x800 + 4 * i);
        if (smr == CAMERA_SMR) {
            ULONG s2cr = rd(s, 0xC00 + 4 * i);
            Log("smmu: camera entry %u, s2cr %08x", i, s2cr);
            found = TRUE;
        }
    }
    MmUnmapIoSpace((PVOID)s, 0x1000);
    return found;
}

static void csiphy_start(volatile UCHAR *phy, ULONG settle, ULONG count)
{
    const UCHAR lanes = count == 1 ? 0x81 : 0xD5; /* data lanes (bits 0, 2, 4, 6) and the clock lane (7) */
    wr(phy, 0x814, lanes);
    wr(phy, 0x818, 0x01);
    wr(phy, 0x81C, 0x02);
    wr(phy, 0x800, 0x03);
    sleep_ms(1);
    wr(phy, 0x800, 0x02);
    for (ULONG i = 0; i < sizeof(csiphy_lanes) / sizeof(csiphy_lanes[0]); i++) {
        const struct phyreg *r = &csiphy_lanes[i];
        wr(phy, r->a, r->kind == 1 ? settle : r->kind == 2 ? 0u : r->v);
        if (r->delay_ms)
            sleep_ms(r->delay_ms);
    }
}

/* three C-PHY trios */
static void csiphy_start_cphy(volatile UCHAR *phy, ULONG settle)
{
    wr(phy, 0x814, 0x2A);
    wr(phy, 0x818, 0x01);
    wr(phy, 0x81C, 0x52);
    wr(phy, 0x800, 0x03);
    sleep_ms(1);
    wr(phy, 0x800, 0x0E);
    for (ULONG i = 0; i < sizeof(csiphy_3ph) / sizeof(csiphy_3ph[0]); i++) {
        const struct phyreg *r = &csiphy_3ph[i];
        wr(phy, r->a, r->kind == 1 ? settle : r->kind == 2 ? 0u : r->v);
        if (r->delay_ms)
            sleep_ms(r->delay_ms);
    }
}

static void csiphy_stop(volatile UCHAR *phy)
{
    wr(phy, 0x814, 0);
    sleep_ms(5);
    wr(phy, 0x818, 0);
    wr(phy, 0x81C, 0);
    wr(phy, 0x800, 0x01);
    sleep_ms(1);
    wr(phy, 0x800, 0);
}

static void pin(volatile UCHAR *tile, ULONG gpio, ULONG func, ULONG pull, BOOLEAN out)
{
    wr(tile, 0x1000 * gpio, pull | (func << 2) | (out ? 1u << 9 : 0));
}


/* reset of the lite image front end (value of cam_vfe_top_ver3, "hardware and registers"): the memory writer keeps no
   address from an earlier session, whose memory may belong to somebody else by now */
static void vfe_reset(volatile UCHAR *vfe)
{
    wr(vfe, 0x0C, 2);
    sleep_ms(10);
}

/* --- the whole chain --- */
struct cam {
    const struct sensor *sn;
    HANDLE spmi[SWITCHES];
    ULONG connections;
    volatile UCHAR *camcc, *cci, *mclk_pin, *sda_pin, *reset_pin, *phy, *vfe, *csid;
    UCHAR *buf[2];
    ULONG exposure, gain, vts; /* sensor lines, gain (256 = 1x), frame length in lines */
    ULONG iova[2];
    BOOLEAN powered, streaming;
};

static BOOLEAN sensor_stream(volatile UCHAR *cci, const struct sensor *sn, BOOLEAN on)
{
    if (sn->byte_regs)
        return cci_write(cci, sn, 0xFE, 0x00, 1) && cci_write(cci, sn, 0x3E, on ? 0x90 : 0x00, 1);
    return cci_write(cci, sn, 0x0100, on, 1);
}

static void hw_unmap(struct cam *c)
{
    if (c->camcc) MmUnmapIoSpace((PVOID)c->camcc, 0x10000);
    if (c->cci) MmUnmapIoSpace((PVOID)c->cci, 0x1000);
    if (c->mclk_pin) MmUnmapIoSpace((PVOID)c->mclk_pin, 0x1000);
    if (c->sda_pin) MmUnmapIoSpace((PVOID)c->sda_pin, 0x2000);
    if (c->reset_pin) MmUnmapIoSpace((PVOID)c->reset_pin, 0x1000);
    if (c->phy) MmUnmapIoSpace((PVOID)c->phy, 0x2000);
    if (c->vfe) MmUnmapIoSpace((PVOID)c->vfe, 0x2200);
    c->camcc = c->cci = c->mclk_pin = c->sda_pin = c->reset_pin = c->phy = c->vfe = c->csid = NULL;
}

/* the sensor's reset line: low holds it in reset */
static NTSTATUS sensor_reset(struct cam *c, BOOLEAN run)
{
    if (!c->sn->reset_gpio)
        return avdd(c->spmi[c->sn->reset_connection], run);
    wr(c->reset_pin, 4, run ? 2 : 0);
    pin(c->reset_pin, 0, 0, 0, TRUE);
    return STATUS_SUCCESS;
}

static void hw_stop(struct cam *c)
{
    if (c->streaming) {
        /* the writer takes "off" only at a frame start: switch it off while frames still come, then wait for one */
        wr(c->vfe, 0x1C00, 0);
        wr(c->vfe, 0x20, 1);
        wr(c->csid, 0x38, 1u << 12);
        wr(c->csid, 0x80, 1);
        for (ULONG i = 0; i < 100 && !(rd(c->csid, 0x30) & (1u << 12)); i++)
            sleep_ms(10);
        sleep_ms(20);
        Log("stop: writer off (status %08x)", rd(c->vfe, 0x1C7C));
        sensor_stream(c->cci, c->sn, FALSE);
        if (c->sn->vaf)
            focus_write(c->cci, c->sn, 0x02, 0x40, 1);
        sleep_ms(100);
        Log("stop: sensor off");
        wr(c->csid, 0x200, 0);
        wr(c->csid, 0x104, 0);
        wr(c->csid, 0x10, 0x1E);
        sleep_ms(20);
        csiphy_stop(c->phy);
        Log("stop: receiver off");
        vfe_reset(c->vfe);
        Log("stop: front end reset");
        c->streaming = FALSE;
    }
    if (c->powered) {
        sensor_reset(c, FALSE);
        sleep_ms(2);
        pin(c->mclk_pin, 0, 0, 1, FALSE);
        for (ULONG i = 0; i < SWITCHES; i++)
            if (c->sn->switches & (1u << i))
                avdd(c->spmi[i], FALSE);
        rails(FALSE, c->sn);
        Log("stop: power off");
        c->powered = FALSE;
    }
    hw_unmap(c);
}

static void hw_exposure(struct cam *c)
{
    volatile UCHAR *cci = c->cci;
    const struct sensor *sn = c->sn;
    if (sn->byte_regs) { /* GC02M1: lines; analog steps (register 0xB6) and the rest digital (0xB1, 0xB2: 0x400 = 1x) */
        static const USHORT step[] = {256, 384, 509, 630, 791, 907, 1037, 1148, 1274};
        ULONG i = 0;
        while (i + 1 < RTL_NUMBER_OF(step) && step[i + 1] <= c->gain)
            i++;
        ULONG rest = c->gain * 0x400 / step[i];
        cci_write(cci, sn, 0xFE, 0x00, 1);
        cci_write(cci, sn, 0x41, (c->vts >> 8) & 0x3F, 1); /* frame length */
        cci_write(cci, sn, 0x42, c->vts & 0xFF, 1);
        cci_write(cci, sn, 0x03, (c->exposure >> 8) & 0x3F, 1);
        cci_write(cci, sn, 0x04, c->exposure & 0xFF, 1);
        cci_write(cci, sn, 0xB6, i, 1);
        cci_write(cci, sn, 0xB1, rest >> 8, 1);
        cci_write(cci, sn, 0xB2, rest & 0xFF, 1);
    } else if (sn->id == sensor_uw.id) {
        cci_write(cci, sn, 0x380e, c->vts >> 8, 1);
        cci_write(cci, sn, 0x380f, c->vts, 1);
        cci_write(cci, sn, 0x3500, c->exposure >> 16, 1);
        cci_write(cci, sn, 0x3501, c->exposure >> 8, 1);
        cci_write(cci, sn, 0x3502, c->exposure, 1);
        cci_write(cci, sn, 0x3508, c->gain >> 8, 1);
        cci_write(cci, sn, 0x3509, c->gain, 1);
    } else {
        cci_write(cci, sn, 0x6028, 0x4000, 2);
        cci_write(cci, sn, 0x0340, c->vts, 2);
        cci_write(cci, sn, 0x0202, c->exposure, 2);
        cci_write(cci, sn, 0x0204, c->gain / 8, 2); /* 32 = 1x */
    }
}

/* while streaming: as a group, so all of it takes effect on the same frame */
static void hw_exposure_group(struct cam *c)
{
    if (c->sn->byte_regs) {
        hw_exposure(c);
    } else if (c->sn->id == sensor_uw.id) {
        cci_write(c->cci, c->sn, 0x3208, 0x00, 1);
        hw_exposure(c);
        cci_write(c->cci, c->sn, 0x3208, 0x10, 1);
        cci_write(c->cci, c->sn, 0x3208, 0xa0, 1);
    } else {
        cci_write(c->cci, c->sn, 0x0104, 1, 1);
        hw_exposure(c);
        cci_write(c->cci, c->sn, 0x0104, 0, 1);
    }
}

/* powers the sensor and starts the stream into buffer 0; on failure everything is off again */
static BOOLEAN hw_start(struct cam *c)
{
    const struct sensor *sn = c->sn;
    const ULONG clocks[] = {0xC018, 0xC034, 0xC03C, 0xC040, 0xC044, 0xC114, 0xC0F4, sn->cci == CCI0_PHYS ? 0xC0D4 : 0xC0F0,
                            sn->phy_branch, sn->timer_branch, sn->mclk_branch};
    if (c->connections <= (sn->reset_gpio ? RESET_PIN : sn->reset_connection) || (sn->switches >> c->connections) || !c->buf[0] || !c->buf[1])
        return FALSE;
    c->camcc = map(CAMCC_PHYS, 0x10000, FALSE);
    if (!c->camcc)
        return FALSE;
    /* never touch a block with its clock off: bit 31 of a clock register = stopped */
    if (!(rd(c->camcc, 0x0000) & 0x80000000u)) {
        Log("start: PLL0 is not locked (boot image without the camera module)");
        goto fail;
    }
    for (ULONG i = 0; i < sizeof(clocks) / sizeof(clocks[0]); i++) {
        if (rd(c->camcc, clocks[i]) & 0x80000000u) {
            Log("start: clock at %04x is off", clocks[i]);
            goto fail;
        }
    }
    if (!smmu_entry()) {
        Log("start: no SMMU entry for the camera");
        goto fail;
    }
    c->cci = map(sn->cci, 0x1000, FALSE);
    c->mclk_pin = map(TLMM_NORTH + 0x1000 * sn->mclk_gpio, 0x1000, FALSE);
    c->sda_pin = map(TLMM_NORTH + 0x1000 * sn->sda_gpio, 0x2000, FALSE);
    if (sn->reset_gpio)
        c->reset_pin = map(sn->reset_tile + 0x1000 * sn->reset_gpio, 0x1000, FALSE);
    c->phy = map(sn->phy, 0x2000, FALSE);
    c->vfe = map(VFE_PHYS, 0x2200, FALSE);
    if (!c->cci || !c->mclk_pin || !c->sda_pin || (sn->reset_gpio && !c->reset_pin) || !c->phy || !c->vfe)
        goto fail;
    c->csid = c->vfe + (CSID_PHYS - VFE_PHYS);

    if (rd(c->camcc, sn->mclk_rcg + 4) & 0x71F) { /* make the sensor clock the 19.2 MHz crystal */
        wr(c->camcc, sn->mclk_rcg + 4, 0);
        wr(c->camcc, sn->mclk_rcg, rd(c->camcc, sn->mclk_rcg) | 1);
    }
    if (sn->timer_rcg && (rd(c->camcc, sn->timer_rcg + 4) & 0x71F) != 0x203) { /* receiver timer: 300 MHz from PLL0 */
        wr(c->camcc, sn->timer_rcg + 4, 0x203);
        wr(c->camcc, sn->timer_rcg, rd(c->camcc, sn->timer_rcg) | 1);
    }
    if (!sn->reset_gpio) {
        UCHAR vin = 1; /* reset pin: low first, high level from the 1.8 V input, as Android sets it */
        spmi(c->spmi[sn->reset_connection], IOCTL_SPMI_WRITE, 0x41, &vin);
        if (!sn->dvdd) /* the digital supply switch is a PM8009 pin too */
            spmi(c->spmi[7], IOCTL_SPMI_WRITE, 0x41, &vin);
    }
    if (!NT_SUCCESS(sensor_reset(c, FALSE)))
        goto fail;
    c->powered = TRUE;
    if (!rails(TRUE, sn))
        goto fail;
    sleep_ms(2);
    for (ULONG i = 0; i < SWITCHES; i++)
        if ((sn->switches & (1u << i)) && !NT_SUCCESS(avdd(c->spmi[i], TRUE)))
            goto fail;
    sleep_ms(2);
    pin(c->mclk_pin, 0, 1, 0, FALSE); /* cam_mclk */
    pin(c->sda_pin, 0, 1, 3, FALSE);  /* cci_i2c, pull-up */
    pin(c->sda_pin + 0x1000, 0, 1, 3, FALSE);
    sleep_ms(10);
    sensor_reset(c, TRUE); /* release reset */
    sleep_ms(10);
    cci_setup(c->cci, sn->bus);
    ULONG id = 0;
    if (!cci_read(c->cci, sn, sn->id_reg, sn->id_len, &id)) {
        Log("start: the %s does not answer", sn->name);
        goto fail;
    }
    Log("start: sensor id %x (%s)", id, sn->name);
    if (id != sn->id)
        goto fail;
    if (!sensor_setup(c->cci, sn))
        goto fail;

    volatile UCHAR *vfe = c->vfe, *csid = c->csid;
    c->streaming = TRUE;
    wr(csid, 0x74, 0);
    wr(csid, 0x24, 0);
    wr(csid, 0x34, 0);
    wr(csid, 0x10, 0x1E);
    sleep_ms(5);
    vfe_reset(vfe);
    Log("start: front end reset");
    /* memory writer, RDI0: takes whatever arrives until the frame ends */
    wr(vfe, 0x10, 0xFFFFFFFF); /* clock gating off */
    wr(vfe, 0x14, 0xFFFFFFFF);
    wr(vfe, 0x18, 0xFFFFFFFF);
    wr(vfe, 0x1A08, 0xFFFFFFFF);
    wr(vfe, 0x1C64, 0xF);          /* burst limit */
    wr(vfe, 0x1C0C, 0xFF01);       /* width, as the Android driver sets it for raw streams; height 0 */
    wr(vfe, 0x1C14, 0xFF01);       /* stride */
    wr(vfe, 0x1C18, 0);            /* packer: unchanged bytes */
    wr(vfe, 0x1C08, BUFFER_BYTES); /* frame increment */
    wr(vfe, 0x1C30, 0);
    wr(vfe, 0x1C34, 1);
    wr(vfe, 0x1C38, 0);
    wr(vfe, 0x1C3C, 1);
    wr(vfe, 0x1C04, c->iova[0]);
    wr(vfe, 0x1C00, (1u << 16) | 1); /* frame based, on */
    wr(vfe, 0x1260, 0);
    wr(vfe, 0x1270, 0);
    wr(vfe, 0x20, 1);              /* take the settings (RDI0) */
    /* RDI0 path: virtual channel 0, data type RAW10 (0x2B), payload dumped as is */
    wr(csid, 0x200, (0x2Bu << 16) | (0xFu << 12) | (1u << 2) | 3u);
    wr(csid, 0x210, 1);
    wr(csid, 0x20C, 0);
    wr(csid, 0x218, 1);
    wr(csid, 0x214, 0);
    wr(csid, 0x228, 1);
    wr(csid, 0x224, 0);
    wr(csid, 0x230, 1);
    wr(csid, 0x22C, 0);
    wr(csid, 0x2B0, 0x9); /* detect overflow */
    wr(csid, 0x204, 2);
    /* CSI-2 receiver: 4 D-PHY lanes (order 3210) or C-PHY trios (order 210, bit 24), input number = CSIPHY number */
    wr(csid, 0x100, sn->trios ? (sn->trios - 1u) | (0x210u << 4) | (sn->phy_number << 20) | (1u << 24)
                              : sn->lanes == 1 ? sn->phy_number << 20
                              : (4u - 1u) | (0x3210u << 4) | (sn->phy_number << 20));
    wr(csid, 0x104, (1u << 6) | 1u);
    /* the input choice takes effect with a hardware reset */
    wr(csid, 0x10, 0x1E);
    sleep_ms(10);
    wr(csid, 0x78, 1);
    wr(csid, 0x28, 0x0FFFFFFF);
    wr(csid, 0x38, 0x7FFFFFFF);
    wr(csid, 0x80, 1);
    wr(csid, 0x208, 0);
    wr(csid, 0x200, rd(csid, 0x200) | 0x80000000u);
    wr(csid, 0x208, 1); /* start at a frame boundary: after the path is on */
    if (sn->vaf)
        focus_write(c->cci, sn, 0x02, 0x00, 1);
    hw_exposure(c); /* before the stream starts */
    if (sn->trios)
        csiphy_start_cphy(c->phy, 19); /* Android: settle time 3.8 us / 200 ns */
    else
        csiphy_start(c->phy, 19, sn->lanes);
    if (!sensor_stream(c->cci, sn, TRUE))
        goto fail;
    wr(vfe, 0x20, 1);
    Log("start: streaming");
    return TRUE;
fail:
    hw_stop(c);
    return FALSE;
}

#define RDI_SOF (1u << 12)

static void hw_clear_sof(struct cam *c)
{
    wr(c->csid, 0x38, RDI_SOF);
    wr(c->csid, 0x80, 1);
}

/* the next frame start; FALSE if none came in a second or the caller wants to stop */
static BOOLEAN hw_wait_sof(struct cam *c, PKEVENT stop)
{
    LARGE_INTEGER t;
    t.QuadPart = -20000LL; /* 2 ms */
    for (ULONG i = 0; i < 500; i++) {
        if (rd(c->csid, 0x30) & RDI_SOF)
            return TRUE;
        if (KeWaitForSingleObject(stop, Executive, KernelMode, FALSE, &t) == STATUS_SUCCESS)
            return FALSE;
    }
    Log("no frame start (rx %08x, packets %u)", rd(c->csid, 0x20), rd(c->csid, 0x160));
    return FALSE;
}

/* the writer takes the address at the next frame start */
static void hw_set_buffer(struct cam *c, ULONG i)
{
    wr(c->vfe, 0x1C04, c->iova[i]);
    wr(c->vfe, 0x20, 1);
}
