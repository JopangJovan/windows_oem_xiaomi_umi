/* nn.exe: neural network test. Builds graphs in Qualcomm's "hexagon_nn" program on the compute DSP and checks the results on the processor.
 * The call numbers are those of the phone's own Android library libhexagon_nn_stub.so. */
#include <windows.h>
#include <stdio.h>
#include "npu.h"

enum { NN_CONFIG = 2, NN_INIT = 9, NN_GETLOG = 12, NN_NODE = 13, NN_CONST = 15, NN_PREPARE = 18, NN_EXECUTE = 19,
       NN_TEARDOWN = 20, NN_VERSION = 29, NN_OP_ID = 30 };

typedef struct { unsigned Src, Index; } NN_IN;
typedef struct { unsigned Rank, Sizes[8], ElementSize; int Zero; float Step; } NN_OUT;
typedef struct { const void *p; unsigned len; } BUF;

static HANDLE Dev;
static DWORD Id;
static BYTE In[0x20000], Out[0x20000];

/* one call: returns the program's result; outputs are copied to "out" */
static int call(unsigned method, unsigned n_in, const BUF *in, unsigned n_out, BUF *out)
{
    NPU_CALL *c = (NPU_CALL *)In;
    DWORD i, n, at = sizeof *c, need = 8;
    ZeroMemory(In, sizeof In);
    c->Handle = Id, c->Method = method, c->Inputs = n_in, c->Outputs = n_out;
    for (i = 0; i < n_in; i++) {
        c->Length[i] = in[i].len;
        CopyMemory(In + at, in[i].p, in[i].len);
        at += (in[i].len + 7) & ~7u;
    }
    for (i = 0; i < n_out; i++) {
        c->Length[n_in + i] = out[i].len;
        need += (out[i].len + 7) & ~7u;
    }
    if (!DeviceIoControl(Dev, NPU_IOCTL_CALL, In, at, Out, need, &n, NULL))
        return -(int)GetLastError();
    if (*(int *)Out)
        return *(int *)Out;
    for (i = 0, at = 8; i < n_out; i++) {
        CopyMemory((void *)out[i].p, Out + at, out[i].len);
        at += (out[i].len + 7) & ~7u;
    }
    return 0;
}

static unsigned op(const char *name)
{
    unsigned len = 0, id = 0xFFFFFFFF;
    while (name[len])
        len++;
    len++;
    BUF in[2] = {{&len, 4}, {name, len}}, out = {&id, 4};
    int rc = call(NN_OP_ID, 2, in, 1, &out);
    if (rc)
        printf("op %s: %d\n", name, rc);
    return id;
}

static int node(unsigned graph, unsigned id, unsigned what, const NN_IN *in, unsigned n_in, const NN_OUT *o, unsigned n_out)
{
    unsigned prim[6] = {graph, id, what, 0 /* no padding */, n_in, n_out};
    BUF b[3] = {{prim, sizeof prim}, {in, n_in * sizeof *in}, {o, n_out * sizeof *o}};
    return call(NN_NODE, 3, b, 0, NULL);
}

#define N 1024u
#define CHECK(x) do { int rc_ = (x); if (rc_) { printf("failed (%d): %s\n", rc_, #x); goto log; } } while (0)

int main(void)
{
    NPU_INFO info = {0};
    DWORD n;
    unsigned graph = 0, ver = 0, i, bad = 0, opIn, opOut, opAdd;
    static float x[N], w[N], y[N];
    Dev = CreateFileW(L"\\\\.\\cdsprpc", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (Dev == INVALID_HANDLE_VALUE) {
        printf("no NPU driver (error %lu)\n", GetLastError());
        return 1;
    }
    if (!DeviceIoControl(Dev, NPU_IOCTL_OPEN, "hexagon_nn", 11, &Id, 4, &n, NULL)) {
        printf("program not loaded (error %lu), see C:\\Windows\\Temp\\qcadsprpc.log\n", GetLastError());
        return 1;
    }
    DeviceIoControl(Dev, NPU_IOCTL_INFO, NULL, 0, &info, sizeof info, &n, NULL);
    printf("program loaded, DSP started in %u ms\n", info.StartMs);
    CHECK(call(NN_CONFIG, 0, NULL, 0, NULL));
    BUF v = {&ver, 4}, g = {&graph, 4};
    CHECK(call(NN_VERSION, 0, NULL, 1, &v));
    CHECK(call(NN_INIT, 0, NULL, 1, &g));
    opIn = op("INPUT"), opOut = op("OUTPUT"), opAdd = op("Add_f");
    printf("version %u, graph %x, ops %u %u %u\n", ver, graph, opIn, opOut, opAdd);

    /* input + constant -> output */
    for (i = 0; i < N; i++)
        x[i] = (float)i, w[i] = 1000.0f - 2.0f * i;
    NN_OUT shape = {4, {1, 1, 1, N}, 4, 0, 0};
    NN_IN both[2] = {{1, 0}, {2, 0}}, fromSum = {3, 0};
    CHECK(node(graph, 1, opIn, NULL, 0, &shape, 1));
    unsigned cprim[7] = {graph, 2, 1, 1, 1, N, sizeof w};
    BUF cb[2] = {{cprim, sizeof cprim}, {w, sizeof w}};
    CHECK(call(NN_CONST, 2, cb, 0, NULL));
    CHECK(node(graph, 3, opAdd, both, 2, &shape, 1));
    CHECK(node(graph, 4, opOut, &fromSum, 1, NULL, 0));
    BUF gi = {&graph, 4};
    CHECK(call(NN_PREPARE, 1, &gi, 0, NULL));
    unsigned ep[7] = {graph, 1, 1, 1, N, sizeof x, sizeof y}, shapeOut[5] = {0};
    BUF eb[2] = {{ep, sizeof ep}, {x, sizeof x}}, er[2] = {{shapeOut, sizeof shapeOut}, {y, sizeof y}};
    CHECK(call(NN_EXECUTE, 2, eb, 2, er));
    for (i = 0; i < N; i++)
        bad += y[i] != x[i] + w[i];
    printf("add of %u numbers: %u wrong, %u bytes back\n", N, bad, shapeOut[4]);
    CHECK(call(NN_TEARDOWN, 1, &gi, 0, NULL));
    printf(bad ? "FAILED\n" : "GOOD\n");
    return bad != 0;
log: {
        static char text[4096];
        unsigned lp[2] = {graph, sizeof text - 1};
        BUF li = {lp, sizeof lp}, lo = {text, sizeof text - 1};
        if (!call(NN_GETLOG, 1, &li, 1, &lo))
            printf("%s\n", text);
    }
    return 1;
}
