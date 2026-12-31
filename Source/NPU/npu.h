/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Interface of qcadsprpc.sys (device \\\\.\\cdsprpc): programs on the compute DSP (Hexagon 698, "NPU") of the Mi 10. Only the programs that come with
 * the driver can be loaded: the DSP's memory accesses are not limited by the SMMU. */
#pragma once

#define NPU_ARGS 16u         /* buffers in one call */
#define NPU_POOL 0x400000u   /* data of one call, 4 MB, every buffer starts on a page of its own */
#define NPU_E_SIZE 0x4E50

#define NPU_IOCTL(n) ((0x8000u << 16) | (3u << 14) | ((0x800u + (n)) << 2)) /* buffered, read + write */
#define NPU_IOCTL_INFO NPU_IOCTL(0) /* out: NPU_INFO */
#define NPU_IOCTL_OPEN NPU_IOCTL(1) /* in: name, up to 32 letters (umi_npu) with the closing 0; out: handle. Starts the DSP */
#define NPU_IOCTL_CALL NPU_IOCTL(2) /* in: NPU_CALL + input data; out: result (8 bytes, 0 = good) + output data. Data at multiples of 8 */

typedef struct {
    unsigned Version;
    unsigned State; /* 0 = not started yet, 1 = running, 2 = failed until the next restart */
    unsigned StartMs;
    unsigned Calls;
} NPU_INFO;

typedef struct {
    unsigned Handle, Method, Inputs, Outputs;
    unsigned Length[NPU_ARGS];
} NPU_CALL;

#ifdef _KERNEL_MODE
#define NPU_FOLDER L"\\SystemRoot\\System32\\drivers\\qcadsprpc8250\\"
void cdsp_rpc_rx(const unsigned char *, unsigned);
void cdsp_rpc_poll(void);
BOOLEAN cdsp_rpc_memory(void), cdsp_rpc_start(void);
int cdsp_rpc_open(const char *name, unsigned *h), cdsp_rpc_close(unsigned h);
int cdsp_rpc_call(unsigned h, unsigned method, const unsigned *len, unsigned n_in, unsigned n_out, const unsigned char *in, unsigned char *out, unsigned ms);
#endif
