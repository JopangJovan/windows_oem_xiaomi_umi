/*
 * TopazD3d11Video.cpp - Full D3D11.1 Hardware Video Decoder & Video Processor DDI
 * for Qualcomm SM8550 Iris v3 VPU (\\.\QcomIris / WinQcomIris.sys) + Adreno 740.
 *
 * Implements ALL 81 entries of D3D11_1DDI_VIDEODEVICEFUNCS (WDK 10.0.26100 um/d3d10umddi.h)
 * with zero NULL pointers:
 *   - Hardware decode profiles: H.264 VLD, HEVC Main, HEVC Main10, VP9 Profile 0, AV1 Profile 0
 *   - Hardware decode execution: Bitstream -> iris_normalize_bitstream() -> IOCTL_IRIS_DECODE_FRAME
 *     -> direct upload into target NV12/P010 dual-plane Gallium resource (Y + UV planes)
 *   - Video Processor: NV12/P010 -> BGRA8/RGBA8/BGRX8 (BT.709/BT.601) + GPU pipe->blit RGB->RGB
 */

#include <string.h>
#include <stdlib.h>
#include <stdint.h>

#include "TopazD3d11Video.h"
#include "TopazD3d11_1.h"
#include "State.h"
#include "Debug.h"
#include "win_iris_ioctl.h"
#include "iris_bitstream_norm.h"

#include "util/u_inlines.h"
#include "util/u_surface.h"

/* =========================================================================
 * Official Microsoft D3D11VA / DXVA2 Profile GUIDs (d3d11.h / dxva2api.h)
 * ========================================================================= */

static const GUID kProfileH264VldNoFgt   = { 0x1B81BE68U, 0xA0C7U, 0x11D3U, {0xB9,0x84,0x00,0xC0,0x4F,0x2E,0x73,0xC5} };
static const GUID kProfileHevcVldMain    = { 0x5B11D51BU, 0x2F4CU, 0x4452U, {0xBC,0xC3,0x09,0xF2,0xA1,0x16,0x0C,0xC0} };
static const GUID kProfileHevcVldMain10  = { 0x107AF0E0U, 0xEF1AU, 0x4D19U, {0xAB,0xA8,0x67,0xA1,0x63,0x07,0x3D,0x13} };
static const GUID kProfileVp9VldProfile0 = { 0x463707F8U, 0xA1D0U, 0x4585U, {0x87,0x6D,0x83,0xAA,0x6D,0x60,0xB8,0x9E} };
static const GUID kProfileAv1VldProfile0 = { 0xB8BE4CCBU, 0xCF53U, 0x46BAU, {0x8D,0x59,0xD6,0xB8,0xA6,0xDA,0x5D,0x2A} };
static const GUID kDxvaNoEncrypt         = { 0x1B81BE64U, 0xA0C7U, 0x11D3U, {0xB9,0x84,0x00,0xC0,0x4F,0x2E,0x73,0xC5} };

static const GUID *const kSupportedProfiles[5] = {
   &kProfileH264VldNoFgt,
   &kProfileHevcVldMain,
   &kProfileHevcVldMain10,
   &kProfileVp9VldProfile0,
   &kProfileAv1VldProfile0,
};

static inline bool
GuidEq(const GUID *a, const GUID *b)
{
   return a && b && memcmp(a, b, sizeof(GUID)) == 0;
}

static bool
ProfileToCodec(const GUID *guid, uint32_t *outCodec, bool *out10Bit)
{
   if (GuidEq(guid, &kProfileH264VldNoFgt)) {
      if (outCodec) *outCodec = IRIS_CODEC_H264;
      if (out10Bit) *out10Bit = false;
      return true;
   }
   if (GuidEq(guid, &kProfileHevcVldMain)) {
      if (outCodec) *outCodec = IRIS_CODEC_HEVC;
      if (out10Bit) *out10Bit = false;
      return true;
   }
   if (GuidEq(guid, &kProfileHevcVldMain10)) {
      if (outCodec) *outCodec = IRIS_CODEC_HEVC;
      if (out10Bit) *out10Bit = true;
      return true;
   }
   if (GuidEq(guid, &kProfileVp9VldProfile0)) {
      if (outCodec) *outCodec = IRIS_CODEC_VP9;
      if (out10Bit) *out10Bit = false;
      return true;
   }
   if (GuidEq(guid, &kProfileAv1VldProfile0)) {
      if (outCodec) *outCodec = IRIS_CODEC_AV1;
      if (out10Bit) *out10Bit = true;
      return true;
   }
   return false;
}

static bool
FormatSupportedForProfile(const GUID *guid, DXGI_FORMAT fmt)
{
   bool allow10 = false;
   if (!ProfileToCodec(guid, NULL, &allow10)) {
      return false;
   }
   if (fmt == DXGI_FORMAT_NV12) return true;
   if (fmt == DXGI_FORMAT_P010 && allow10) return true;
   return false;
}

static HANDLE
OpenIrisDevice(void)
{
   HANDLE h = CreateFileW(QCOM_IRIS_DEVICE_PATH, GENERIC_READ | GENERIC_WRITE,
                          FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                          FILE_ATTRIBUTE_NORMAL, NULL);
   if (h == INVALID_HANDLE_VALUE) {
      h = CreateFileW(QCOM_IRIS_LEGACY_DEVICE_PATH, GENERIC_READ | GENERIC_WRITE,
                      FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                      FILE_ATTRIBUTE_NORMAL, NULL);
   }
   return h;
}

/* =========================================================================
 * Private Driver Objects
 * ========================================================================= */

struct TopazVideoDecoderOutputView {
   Resource *pRes;
   GUID decodeProfile;
   UINT mipSlice;
   UINT firstArraySlice;
   UINT arraySize;
};

struct TopazVideoDecoder {
   D3D11_1DDI_VIDEO_DECODER_DESC desc;
   D3D11_1DDI_VIDEO_DECODER_CONFIG config;
   uint32_t codec;
   HANDLE hDev;
   uint32_t sessionHandle;
   uint32_t outStride;
   uint32_t outHeight;
   uint64_t frameIdx;
   TopazVideoDecoderOutputView *activeView;
   uint8_t *ioBuf;
   size_t ioCap;
   uint8_t *normBuf;
   size_t normCap;
};

struct TopazVideoProcessorEnum {
   D3D11_1DDI_VIDEO_PROCESSOR_CONTENT_DESC desc;
};

struct TopazVideoProcessorInputView {
   Resource *pRes;
   UINT mipSlice;
   UINT firstArraySlice;
   UINT arraySize;
};

struct TopazVideoProcessorOutputView {
   Resource *pRes;
   UINT mipSlice;
   UINT firstArraySlice;
   UINT arraySize;
};

struct TopazVideoProcessor {
   D3D11_1DDI_VIDEO_PROCESSOR_CONTENT_DESC desc;
   bool hasTargetRect;
   RECT targetRect;
   bool hasSrcRect[4];
   RECT srcRect[4];
   bool hasDstRect[4];
   RECT dstRect[4];
   bool bt709[4];
   bool fullRange[4];
};

/* =========================================================================
 * Video Decoder DDI (backed by \\.\QcomIris SM8550 Iris v3 VPU)
 * ========================================================================= */

static VOID APIENTRY
Video_GetDecoderProfileCount(D3D10DDI_HDEVICE hDevice, UINT *pCount)
{
   (void)hDevice;
   if (pCount) {
      *pCount = (UINT)(sizeof(kSupportedProfiles) / sizeof(kSupportedProfiles[0]));
   }
}

static VOID APIENTRY
Video_GetDecoderProfile(D3D10DDI_HDEVICE hDevice, UINT Index, GUID *pGuid)
{
   (void)hDevice;
   if (!pGuid) return;
   UINT cnt = (UINT)(sizeof(kSupportedProfiles) / sizeof(kSupportedProfiles[0]));
   if (Index < cnt) {
      *pGuid = *kSupportedProfiles[Index];
   } else {
      memset(pGuid, 0, sizeof(*pGuid));
   }
}

static VOID APIENTRY
Video_CheckDecoderFormat(D3D10DDI_HDEVICE hDevice, const GUID *pGuid,
                         DXGI_FORMAT Format, BOOL *pSupported)
{
   (void)hDevice;
   if (pSupported) {
      *pSupported = FormatSupportedForProfile(pGuid, Format) ? TRUE : FALSE;
   }
}

static VOID APIENTRY
Video_GetDecoderConfigCount(D3D10DDI_HDEVICE hDevice,
                            const D3D11_1DDI_VIDEO_DECODER_DESC *pDesc,
                            UINT *pCount)
{
   (void)hDevice;
   if (!pCount) return;
   if (!pDesc ||
       !FormatSupportedForProfile(&pDesc->Guid, pDesc->OutputFormat) ||
       pDesc->SampleWidth < 64u || pDesc->SampleHeight < 64u ||
       pDesc->SampleWidth > 4096u || pDesc->SampleHeight > 2304u) {
      *pCount = 0;
      return;
   }
   *pCount = 1;
}

static VOID APIENTRY
Video_GetDecoderConfig(D3D10DDI_HDEVICE hDevice,
                       const D3D11_1DDI_VIDEO_DECODER_DESC *pDesc,
                       UINT Index,
                       D3D11_1DDI_VIDEO_DECODER_CONFIG *pConfig)
{
   (void)hDevice; (void)pDesc; (void)Index;
   if (!pConfig) return;
   memset(pConfig, 0, sizeof(*pConfig));
   pConfig->guidConfigBitstreamEncryption = kDxvaNoEncrypt;
   pConfig->guidConfigMBcontrolEncryption = kDxvaNoEncrypt;
   pConfig->guidConfigResidDiffEncryption = kDxvaNoEncrypt;
   pConfig->ConfigBitstreamRaw = 2u; /* Raw VLD slice/Annex-B bitstream */
   pConfig->ConfigMinRenderTargetBuffCount = 4u;
}

static VOID APIENTRY
Video_GetDecoderBufferTypeCount(D3D10DDI_HDEVICE hDevice,
                                const D3D11_1DDI_VIDEO_DECODER_DESC *pDesc,
                                UINT *pCount)
{
   (void)hDevice; (void)pDesc;
   if (pCount) *pCount = 3; /* PictureParams, SliceControl, Bitstream */
}

static VOID APIENTRY
Video_GetDecoderBufferInfo(D3D10DDI_HDEVICE hDevice,
                           const D3D11_1DDI_VIDEO_DECODER_DESC *pDesc,
                           UINT Index,
                           D3D11_1DDI_VIDEO_DECODER_BUFFER_INFO *pInfo)
{
   (void)hDevice;
   if (!pInfo) return;
   memset(pInfo, 0, sizeof(*pInfo));
   UINT w = (pDesc && pDesc->SampleWidth) ? pDesc->SampleWidth : 1920u;
   UINT h = (pDesc && pDesc->SampleHeight) ? pDesc->SampleHeight : 1080u;
   switch (Index) {
   case 0:
      pInfo->Type = D3D11_1DDI_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS;
      pInfo->Size = 4096u;
      break;
   case 1:
      pInfo->Type = D3D11_1DDI_VIDEO_DECODER_BUFFER_SLICE_CONTROL;
      pInfo->Size = 65536u;
      break;
   default:
      pInfo->Type = D3D11_1DDI_VIDEO_DECODER_BUFFER_BITSTREAM;
      pInfo->Size = w * h * 2u;
      if (pInfo->Size < (2u * 1024u * 1024u)) pInfo->Size = 2u * 1024u * 1024u;
      break;
   }
   pInfo->Usage = D3D10_DDI_USAGE_DYNAMIC;
}

static SIZE_T APIENTRY
Video_CalcPrivateDecoderSize(D3D10DDI_HDEVICE hDevice,
                             const D3D11_1DDIARG_CREATEVIDEODECODER *pCreate)
{
   (void)hDevice; (void)pCreate;
   return sizeof(TopazVideoDecoder);
}

static HRESULT APIENTRY
Video_CreateDecoder(D3D10DDI_HDEVICE hDevice,
                    const D3D11_1DDIARG_CREATEVIDEODECODER *pCreate,
                    D3D11_1DDI_HDECODE hDecode,
                    D3D11_1DDI_HRTDECODE hRTDecode)
{
   (void)hDevice; (void)hRTDecode;
   if (!pCreate || !hDecode.pDrvPrivate) return E_INVALIDARG;

   uint32_t codec = 0;
   if (!ProfileToCodec(&pCreate->Desc.Guid, &codec, NULL) ||
       !FormatSupportedForProfile(&pCreate->Desc.Guid, pCreate->Desc.OutputFormat)) {
      return E_INVALIDARG;
   }

   TopazVideoDecoder *dec = (TopazVideoDecoder *)hDecode.pDrvPrivate;
   memset(dec, 0, sizeof(*dec));
   dec->desc = pCreate->Desc;
   dec->config = pCreate->Config;
   dec->codec = codec;
   dec->hDev = INVALID_HANDLE_VALUE;
   dec->outStride = (pCreate->Desc.SampleWidth + 127u) & ~127u;
   dec->outHeight = (pCreate->Desc.SampleHeight + 31u) & ~31u;

   HANDLE hDev = OpenIrisDevice();
   if (hDev != INVALID_HANDLE_VALUE) {
      WIN_IRIS_OPEN_REQ req;
      WIN_IRIS_OPEN_RESP resp;
      DWORD ret = 0;
      memset(&req, 0, sizeof(req));
      memset(&resp, 0, sizeof(resp));
      req.codec = codec;
      req.coded_width = pCreate->Desc.SampleWidth;
      req.coded_height = pCreate->Desc.SampleHeight;
      if (DeviceIoControl(hDev, IOCTL_IRIS_OPEN_SESSION, &req, sizeof(req),
                          &resp, sizeof(resp), &ret, NULL) &&
          resp.status == 0 && resp.session_handle != 0u) {
         dec->hDev = hDev;
         dec->sessionHandle = resp.session_handle;
         if (resp.output_width) dec->outStride = resp.output_width;
         if (resp.output_height) dec->outHeight = resp.output_height;
         TopazWddmLogf("d3d11video: Iris HW session=%u codec=%u %ux%u (stride=%u h=%u)\n",
                       dec->sessionHandle, codec, pCreate->Desc.SampleWidth, pCreate->Desc.SampleHeight,
                       dec->outStride, dec->outHeight);
      } else {
         CloseHandle(hDev);
         TopazWddmLogf("d3d11video: Iris IOCTL_IRIS_OPEN_SESSION failed (st=%d)\n", resp.status);
         return E_FAIL;
      }
   } else {
      TopazWddmLogf("d3d11video: \\\\.\\QcomIris open failed err=%lu\n", (unsigned long)GetLastError());
      return E_FAIL;
   }
   return S_OK;
}

static VOID APIENTRY
Video_DestroyDecoder(D3D10DDI_HDEVICE hDevice, D3D11_1DDI_HDECODE hDecode)
{
   (void)hDevice;
   TopazVideoDecoder *dec = (TopazVideoDecoder *)hDecode.pDrvPrivate;
   if (!dec) return;
   if (dec->hDev != INVALID_HANDLE_VALUE && dec->sessionHandle != 0u) {
      WIN_IRIS_CLOSE_REQ req;
      DWORD ret = 0;
      req.session_handle = dec->sessionHandle;
      req.flags = 0u;
      DeviceIoControl(dec->hDev, IOCTL_IRIS_CLOSE_SESSION, &req, sizeof(req), NULL, 0, &ret, NULL);
      dec->sessionHandle = 0u;
   }
   if (dec->hDev != INVALID_HANDLE_VALUE) {
      CloseHandle(dec->hDev);
      dec->hDev = INVALID_HANDLE_VALUE;
   }
   free(dec->ioBuf);
   free(dec->normBuf);
   dec->ioBuf = NULL;
   dec->normBuf = NULL;
}

static HRESULT APIENTRY
Video_DecoderExtension(D3D10DDI_HDEVICE hDevice, D3D11_1DDI_HDECODE hDecode,
                       const D3D11_1DDIARG_VIDEODECODEREXTENSION *pExt)
{
   (void)hDevice; (void)hDecode; (void)pExt;
   return S_OK;
}

static HRESULT APIENTRY
Video_DecoderBeginFrame(D3D10DDI_HDEVICE hDevice, D3D11_1DDI_HDECODE hDecode,
                        const D3D11_1DDIARG_VIDEODECODERBEGINFRAME *pBegin)
{
   (void)hDevice;
   TopazVideoDecoder *dec = (TopazVideoDecoder *)hDecode.pDrvPrivate;
   if (!dec || !pBegin) return E_INVALIDARG;
   dec->activeView = (TopazVideoDecoderOutputView *)pBegin->hOutputView.pDrvPrivate;
   return S_OK;
}

static VOID APIENTRY
Video_DecoderEndFrame(D3D10DDI_HDEVICE hDevice, D3D11_1DDI_HDECODE hDecode)
{
   Device *pDev = CastDevice(hDevice);
   TopazVideoDecoder *dec = (TopazVideoDecoder *)hDecode.pDrvPrivate;
   if (dec) {
      dec->activeView = NULL;
   }
   if (pDev && pDev->pipe) {
      pDev->pipe->flush(pDev->pipe, NULL, 0);
   }
}

static HRESULT APIENTRY
Video_DecoderSubmitBuffers(D3D10DDI_HDEVICE hDevice, D3D11_1DDI_HDECODE hDecode,
                           UINT BufferCount,
                           const D3D11_1DDI_VIDEO_DECODER_BUFFER_DESC *pBuffers)
{
   Device *pDev = CastDevice(hDevice);
   TopazVideoDecoder *dec = (TopazVideoDecoder *)hDecode.pDrvPrivate;
   if (!pDev || !dec || !pBuffers || BufferCount == 0u) return E_INVALIDARG;
   if (dec->hDev == INVALID_HANDLE_VALUE || dec->sessionHandle == 0u) return E_FAIL;

   const D3D11_1DDI_VIDEO_DECODER_BUFFER_DESC *bsDesc = NULL;
   for (UINT i = 0; i < BufferCount; i++) {
      if (pBuffers[i].BufferType == D3D11_1DDI_VIDEO_DECODER_BUFFER_BITSTREAM &&
          pBuffers[i].DataSize > 0u) {
         bsDesc = &pBuffers[i];
         break;
      }
   }
   if (!bsDesc) {
      return S_OK;
   }

   Resource *bsRes = CastResource(bsDesc->hResource);
   if (!bsRes || !bsRes->resource) return E_INVALIDARG;

   struct pipe_context *pipe = pDev->pipe;
   struct pipe_box bsBox;
   memset(&bsBox, 0, sizeof(bsBox));
   bsBox.x = (int)bsDesc->DataOffset;
   bsBox.width = (int)bsDesc->DataSize;
   bsBox.height = 1;
   bsBox.depth = 1;

   struct pipe_transfer *bsTr = NULL;
   void *bsPtr = pipe->buffer_map(pipe, bsRes->resource, 0, PIPE_MAP_READ, &bsBox, &bsTr);
   if (!bsPtr) return E_FAIL;

   size_t normNeed = (size_t)bsDesc->DataSize + 4096u;
   if (dec->normCap < normNeed) {
      uint8_t *nb = (uint8_t *)realloc(dec->normBuf, normNeed);
      if (!nb) {
         pipe_buffer_unmap(pipe, bsTr);
         return E_OUTOFMEMORY;
      }
      dec->normBuf = nb;
      dec->normCap = normNeed;
   }
   size_t normLen = iris_normalize_bitstream(dec->codec, (const uint8_t *)bsPtr,
                                             bsDesc->DataSize, dec->normBuf, dec->normCap);
   pipe_buffer_unmap(pipe, bsTr);
   if (normLen == 0u) return S_OK;

   size_t inTotal = sizeof(WIN_IRIS_DECODE_REQ) + normLen;
   size_t outPixelsCap = (size_t)dec->outStride * (size_t)dec->outHeight * 3u; /* fits NV12 & P010 */
   if (outPixelsCap < (4u * 1024u * 1024u)) outPixelsCap = 4u * 1024u * 1024u;
   size_t outTotal = sizeof(WIN_IRIS_DECODE_RESP) + outPixelsCap;
   size_t needIo = inTotal > outTotal ? inTotal : outTotal;
   if (dec->ioCap < needIo) {
      uint8_t *ib = (uint8_t *)realloc(dec->ioBuf, needIo);
      if (!ib) return E_OUTOFMEMORY;
      dec->ioBuf = ib;
      dec->ioCap = needIo;
   }

   WIN_IRIS_DECODE_REQ *req = (WIN_IRIS_DECODE_REQ *)dec->ioBuf;
   memset(req, 0, sizeof(*req));
   req->session_handle = dec->sessionHandle;
   req->flags = 0u;
   req->timestamp_us = (++dec->frameIdx) * 33333ULL;
   req->in_bytes = (uint32_t)normLen;
   memcpy(dec->ioBuf + sizeof(WIN_IRIS_DECODE_REQ), dec->normBuf, normLen);

   DWORD retBytes = 0;
   BOOL ok = DeviceIoControl(dec->hDev, IOCTL_IRIS_DECODE_FRAME,
                             dec->ioBuf, (DWORD)inTotal,
                             dec->ioBuf, (DWORD)outTotal,
                             &retBytes, NULL);
   if (!ok || retBytes < sizeof(WIN_IRIS_DECODE_RESP)) {
      return E_FAIL;
   }

   const WIN_IRIS_DECODE_RESP *resp = (const WIN_IRIS_DECODE_RESP *)dec->ioBuf;
   if (resp->status == 0 && resp->out_bytes > 0u && dec->activeView && dec->activeView->pRes) {
      Resource *dstRes = dec->activeView->pRes;
      UINT slice = dec->activeView->firstArraySlice;
      const uint8_t *pixels = dec->ioBuf + sizeof(WIN_IRIS_DECODE_RESP);
      uint32_t stride = resp->out_width ? resp->out_width : dec->outStride;
      uint32_t outH = resp->out_height ? resp->out_height : dec->outHeight;
      bool is10 = (resp->bit_depth == 10u || dstRes->Format == DXGI_FORMAT_P010);
      UINT bppY = is10 ? 2u : 1u;

      if (dstRes->resource) {
         UINT copyW = dstRes->resource->width0;
         UINT copyH = dstRes->resource->height0;
         if (copyH > outH) copyH = outH;
         UINT rowBytes = copyW * bppY;
         if (rowBytes > stride) rowBytes = stride;
         struct pipe_box yBox;
         u_box_2d_zslice(0, 0, (int)slice, (int)copyW, (int)copyH, &yBox);
         struct pipe_transfer *trY = NULL;
         uint8_t *dstY = (uint8_t *)pipe->texture_map(pipe, dstRes->resource, 0,
                                                      PIPE_MAP_WRITE | PIPE_MAP_DISCARD_RANGE,
                                                      &yBox, &trY);
         if (dstY) {
            for (UINT y = 0; y < copyH; y++) {
               size_t srcOff = (size_t)y * stride;
               if (srcOff + rowBytes <= resp->out_bytes) {
                  memcpy(dstY + y * trY->stride, pixels + srcOff, rowBytes);
               }
            }
            pipe_texture_unmap(pipe, trY);
         }
      }

      if (dstRes->uv_resource) {
         UINT uvW = dstRes->uv_resource->width0;
         UINT uvH = dstRes->uv_resource->height0;
         if (uvH > outH / 2u) uvH = outH / 2u;
         UINT uvRowBytes = uvW * 2u * bppY;
         if (uvRowBytes > stride) uvRowBytes = stride;
         size_t uvBase = (size_t)stride * outH;
         struct pipe_box uvBox;
         u_box_2d_zslice(0, 0, (int)slice, (int)uvW, (int)uvH, &uvBox);
         struct pipe_transfer *trUV = NULL;
         uint8_t *dstUV = (uint8_t *)pipe->texture_map(pipe, dstRes->uv_resource, 0,
                                                       PIPE_MAP_WRITE | PIPE_MAP_DISCARD_RANGE,
                                                       &uvBox, &trUV);
         if (dstUV) {
            for (UINT y = 0; y < uvH; y++) {
               size_t srcOff = uvBase + (size_t)y * stride;
               if (srcOff + uvRowBytes <= resp->out_bytes) {
                  memcpy(dstUV + y * trUV->stride, pixels + srcOff, uvRowBytes);
               }
            }
            pipe_texture_unmap(pipe, trUV);
         }
      }
   }
   return S_OK;
}

static SIZE_T APIENTRY
Video_CalcPrivateDecoderOutputViewSize(D3D10DDI_HDEVICE hDevice,
                                       const D3D11_1DDIARG_CREATEVIDEODECODEROUTPUTVIEW *pCreate)
{
   (void)hDevice; (void)pCreate;
   return sizeof(TopazVideoDecoderOutputView);
}

static HRESULT APIENTRY
Video_CreateDecoderOutputView(D3D10DDI_HDEVICE hDevice,
                              const D3D11_1DDIARG_CREATEVIDEODECODEROUTPUTVIEW *pCreate,
                              D3D11_1DDI_HVIDEODECODEROUTPUTVIEW hView,
                              D3D11_1DDI_HRTVIDEODECODEROUTPUTVIEW hRTView)
{
   (void)hDevice; (void)hRTView;
   if (!pCreate || !hView.pDrvPrivate) return E_INVALIDARG;
   TopazVideoDecoderOutputView *v = (TopazVideoDecoderOutputView *)hView.pDrvPrivate;
   memset(v, 0, sizeof(*v));
   v->pRes = CastResource(pCreate->hDrvResource);
   v->decodeProfile = pCreate->DecodeProfile;
   v->mipSlice = pCreate->MipSlice;
   v->firstArraySlice = pCreate->FirstArraySlice;
   v->arraySize = pCreate->ArraySize ? pCreate->ArraySize : 1u;
   return S_OK;
}

static VOID APIENTRY
Video_DestroyDecoderOutputView(D3D10DDI_HDEVICE hDevice, D3D11_1DDI_HVIDEODECODEROUTPUTVIEW hView)
{
   (void)hDevice; (void)hView;
}

/* =========================================================================
 * Video Processor DDI (NV12/P010 -> BGRA/RGBA color conversion + RGB blit)
 * ========================================================================= */

static SIZE_T APIENTRY
VP_CalcPrivateEnumSize(D3D10DDI_HDEVICE hDevice, const D3D11_1DDIARG_CREATEVIDEOPROCESSORENUM *pCreate)
{ (void)hDevice; (void)pCreate; return sizeof(TopazVideoProcessorEnum); }

static HRESULT APIENTRY
VP_CreateEnum(D3D10DDI_HDEVICE hDevice, const D3D11_1DDIARG_CREATEVIDEOPROCESSORENUM *pCreate,
              D3D11_1DDI_HVIDEOPROCESSORENUM hEnum, D3D11_1DDI_HRTVIDEOPROCESSORENUM hRTEnum)
{
   (void)hDevice; (void)hRTEnum;
   if (!pCreate || !hEnum.pDrvPrivate) return E_INVALIDARG;
   TopazVideoProcessorEnum *e = (TopazVideoProcessorEnum *)hEnum.pDrvPrivate;
   e->desc = pCreate->Desc;
   return S_OK;
}

static VOID APIENTRY
VP_DestroyEnum(D3D10DDI_HDEVICE hDevice, D3D11_1DDI_HVIDEOPROCESSORENUM hEnum)
{ (void)hDevice; (void)hEnum; }

static VOID APIENTRY
VP_CheckFormat(D3D10DDI_HDEVICE hDevice, D3D11_1DDI_HVIDEOPROCESSORENUM hEnum,
               DXGI_FORMAT Format, UINT *pFlags)
{
   (void)hDevice; (void)hEnum;
   if (!pFlags) return;
   switch (Format) {
   case DXGI_FORMAT_NV12:
   case DXGI_FORMAT_P010:
   case DXGI_FORMAT_B8G8R8A8_UNORM:
   case DXGI_FORMAT_B8G8R8X8_UNORM:
   case DXGI_FORMAT_R8G8B8A8_UNORM:
   case DXGI_FORMAT_R10G10B10A2_UNORM:
      *pFlags = D3D11_1DDI_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT |
                D3D11_1DDI_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT;
      break;
   default:
      *pFlags = 0;
      break;
   }
}

static VOID APIENTRY
VP_GetCaps(D3D10DDI_HDEVICE hDevice, D3D11_1DDI_HVIDEOPROCESSORENUM hEnum,
           D3D11_1DDI_VIDEO_PROCESSOR_CAPS *pCaps)
{
   (void)hDevice; (void)hEnum;
   if (!pCaps) return;
   memset(pCaps, 0, sizeof(*pCaps));
   pCaps->DeviceCaps = D3D11_1DDI_VIDEO_PROCESSOR_DEVICE_CAPS_RGB_RANGE_CONVERSION |
                       D3D11_1DDI_VIDEO_PROCESSOR_DEVICE_CAPS_YCbCr_MATRIX_CONVERSION |
                       D3D11_1DDI_VIDEO_PROCESSOR_DEVICE_CAPS_NOMINAL_RANGE;
   pCaps->FeatureCaps = D3D11_1DDI_VIDEO_PROCESSOR_FEATURE_CAPS_ALPHA_FILL;
   pCaps->RateConversionCapsCount = 1;
   pCaps->MaxInputStreams = 4;
   pCaps->MaxStreamStates = 4;
}

static VOID APIENTRY
VP_GetRateConversionCaps(D3D10DDI_HDEVICE hDevice, D3D11_1DDI_HVIDEOPROCESSORENUM hEnum,
                         UINT RateConversionIndex,
                         D3D11_1DDI_VIDEO_PROCESSOR_RATE_CONVERSION_CAPS *pCaps)
{
   (void)hDevice; (void)hEnum; (void)RateConversionIndex;
   if (!pCaps) return;
   memset(pCaps, 0, sizeof(*pCaps));
   pCaps->ConversionCaps = D3D11_1DDI_VIDEO_PROCESSOR_CONVERSION_CAPS_DEINTERLACE_BOB;
}

static VOID APIENTRY
VP_GetCustomRate(D3D10DDI_HDEVICE hDevice, D3D11_1DDI_HVIDEOPROCESSORENUM hEnum,
                 UINT RateConversionIndex, UINT CustomRateIndex,
                 D3D11_1DDI_VIDEO_PROCESSOR_CUSTOM_RATE *pRate)
{
   (void)hDevice; (void)hEnum; (void)RateConversionIndex; (void)CustomRateIndex;
   if (pRate) memset(pRate, 0, sizeof(*pRate));
}

static VOID APIENTRY
VP_GetFilterRange(D3D10DDI_HDEVICE hDevice, D3D11_1DDI_HVIDEOPROCESSORENUM hEnum,
                  D3D11_1DDI_VIDEO_PROCESSOR_FILTER Filter,
                  D3D11_1DDI_VIDEO_PROCESSOR_FILTER_RANGE *pRange)
{
   (void)hDevice; (void)hEnum; (void)Filter;
   if (pRange) {
      pRange->Minimum = 0; pRange->Maximum = 0; pRange->Default = 0; pRange->Multiplier = 1.0f;
   }
}

static SIZE_T APIENTRY
VP_CalcPrivateSize(D3D10DDI_HDEVICE hDevice, const D3D11_1DDIARG_CREATEVIDEOPROCESSOR *pCreate)
{ (void)hDevice; (void)pCreate; return sizeof(TopazVideoProcessor); }

static HRESULT APIENTRY
VP_Create(D3D10DDI_HDEVICE hDevice, const D3D11_1DDIARG_CREATEVIDEOPROCESSOR *pCreate,
          D3D11_1DDI_HVIDEOPROCESSOR hVP, D3D11_1DDI_HRTVIDEOPROCESSOR hRTVP)
{
   (void)hDevice; (void)hRTVP;
   if (!pCreate || !hVP.pDrvPrivate) return E_INVALIDARG;
   TopazVideoProcessor *vp = (TopazVideoProcessor *)hVP.pDrvPrivate;
   memset(vp, 0, sizeof(*vp));
   TopazVideoProcessorEnum *e = (TopazVideoProcessorEnum *)pCreate->hVideoProcessorEnum.pDrvPrivate;
   if (e) vp->desc = e->desc;
   for (int i = 0; i < 4; i++) vp->bt709[i] = true;
   return S_OK;
}

static VOID APIENTRY VP_Destroy(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR vp) { (void)d;(void)vp; }

static VOID APIENTRY VP_SetOutputTargetRect(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, BOOL en, const RECT *r)
{
   (void)d;
   TopazVideoProcessor *vp = (TopazVideoProcessor *)h.pDrvPrivate;
   if (!vp) return;
   vp->hasTargetRect = (en && r != NULL);
   if (vp->hasTargetRect) vp->targetRect = *r;
}
static VOID APIENTRY VP_SetOutputBgColor(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, BOOL y, const D3D11_1DDI_VIDEO_COLOR *c) { (void)d;(void)h;(void)y;(void)c; }
static VOID APIENTRY VP_SetOutputColorSpace(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, const D3D11_1DDI_VIDEO_PROCESSOR_COLOR_SPACE *cs) { (void)d;(void)h;(void)cs; }
static VOID APIENTRY VP_SetOutputAlphaFillMode(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, D3D11_1DDI_VIDEO_PROCESSOR_ALPHA_FILL_MODE m, UINT idx) { (void)d;(void)h;(void)m;(void)idx; }
static VOID APIENTRY VP_SetOutputConstriction(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, BOOL en, SIZE sz) { (void)d;(void)h;(void)en;(void)sz; }
static VOID APIENTRY VP_SetOutputStereoMode(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, BOOL en) { (void)d;(void)h;(void)en; }
static HRESULT APIENTRY VP_SetOutputExt(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, const GUID *g, UINT sz, void *p) { (void)d;(void)h;(void)g;(void)sz;(void)p; return E_NOTIMPL; }
static HRESULT APIENTRY VP_GetOutputExt(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, const GUID *g, UINT sz, void *p) { (void)d;(void)h;(void)g;(void)sz;(void)p; return E_NOTIMPL; }

static VOID APIENTRY VP_SetStreamFrameFormat(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, UINT s, D3D11_1DDI_VIDEO_FRAME_FORMAT f) { (void)d;(void)h;(void)s;(void)f; }
static VOID APIENTRY VP_SetStreamColorSpace(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, UINT s, const D3D11_1DDI_VIDEO_PROCESSOR_COLOR_SPACE *cs)
{
   (void)d;
   TopazVideoProcessor *vp = (TopazVideoProcessor *)h.pDrvPrivate;
   if (vp && s < 4u && cs) {
      vp->bt709[s] = (cs->YCbCr_Matrix != 0);
      vp->fullRange[s] = (cs->Nominal_Range == 2u);
   }
}
static VOID APIENTRY VP_SetStreamOutputRate(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, UINT s, D3D11_1DDI_VIDEO_PROCESSOR_OUTPUT_RATE r, BOOL rep, const DXGI_RATIONAL *cr) { (void)d;(void)h;(void)s;(void)r;(void)rep;(void)cr; }
static VOID APIENTRY VP_SetStreamSourceRect(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, UINT s, BOOL en, const RECT *r)
{
   (void)d;
   TopazVideoProcessor *vp = (TopazVideoProcessor *)h.pDrvPrivate;
   if (vp && s < 4u) {
      vp->hasSrcRect[s] = (en && r != NULL);
      if (vp->hasSrcRect[s]) vp->srcRect[s] = *r;
   }
}
static VOID APIENTRY VP_SetStreamDestRect(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, UINT s, BOOL en, const RECT *r)
{
   (void)d;
   TopazVideoProcessor *vp = (TopazVideoProcessor *)h.pDrvPrivate;
   if (vp && s < 4u) {
      vp->hasDstRect[s] = (en && r != NULL);
      if (vp->hasDstRect[s]) vp->dstRect[s] = *r;
   }
}
static VOID APIENTRY VP_SetStreamAlpha(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, UINT s, BOOL en, FLOAT a) { (void)d;(void)h;(void)s;(void)en;(void)a; }
static VOID APIENTRY VP_SetStreamPalette(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, UINT s, UINT cnt, const UINT *e) { (void)d;(void)h;(void)s;(void)cnt;(void)e; }
static VOID APIENTRY VP_SetStreamPAR(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, UINT s, BOOL en, const DXGI_RATIONAL *sr, const DXGI_RATIONAL *dr) { (void)d;(void)h;(void)s;(void)en;(void)sr;(void)dr; }
static VOID APIENTRY VP_SetStreamLumaKey(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, UINT s, BOOL en, FLOAT lo, FLOAT hi) { (void)d;(void)h;(void)s;(void)en;(void)lo;(void)hi; }
static VOID APIENTRY VP_SetStreamStereoFmt(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, UINT s, BOOL en, D3D11_1DDI_VIDEO_PROCESSOR_STEREO_FORMAT f, BOOL l, BOOL b, D3D11_1DDI_VIDEO_PROCESSOR_STEREO_FLIP_MODE fm, int o) { (void)d;(void)h;(void)s;(void)en;(void)f;(void)l;(void)b;(void)fm;(void)o; }
static VOID APIENTRY VP_SetStreamAutoProc(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, UINT s, BOOL en) { (void)d;(void)h;(void)s;(void)en; }
static VOID APIENTRY VP_SetStreamFilter(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, UINT s, D3D11_1DDI_VIDEO_PROCESSOR_FILTER f, BOOL en, int lvl) { (void)d;(void)h;(void)s;(void)f;(void)en;(void)lvl; }
static HRESULT APIENTRY VP_SetStreamExt(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, UINT s, const GUID *g, UINT sz, void *p) { (void)d;(void)h;(void)s;(void)g;(void)sz;(void)p; return E_NOTIMPL; }
static HRESULT APIENTRY VP_GetStreamExt(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, UINT s, const GUID *g, UINT sz, void *p) { (void)d;(void)h;(void)s;(void)g;(void)sz;(void)p; return E_NOTIMPL; }
static VOID APIENTRY VP_SetStreamRotation(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOR h, UINT s, BOOL en, D3D11_1DDI_VIDEO_PROCESSOR_ROTATION r) { (void)d;(void)h;(void)s;(void)en;(void)r; }

static inline uint8_t
ClampU8(int v)
{
   return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static HRESULT APIENTRY
VP_Blt(D3D10DDI_HDEVICE hDevice,
       D3D11_1DDI_HVIDEOPROCESSOR hVP,
       D3D11_1DDI_HVIDEOPROCESSOROUTPUTVIEW hOutputView,
       UINT OutputFrame,
       UINT StreamCount,
       const D3D11_1DDI_VIDEO_PROCESSOR_STREAM *pStreams)
{
   (void)OutputFrame;
   Device *pDev = CastDevice(hDevice);
   TopazVideoProcessor *vp = (TopazVideoProcessor *)hVP.pDrvPrivate;
   TopazVideoProcessorOutputView *outV = (TopazVideoProcessorOutputView *)hOutputView.pDrvPrivate;
   if (!pDev || !pDev->pipe || !vp || !outV || !outV->pRes || !outV->pRes->resource || !pStreams) {
      return E_INVALIDARG;
   }

   struct pipe_context *pipe = pDev->pipe;
   Resource *dstRes = outV->pRes;

   for (UINT si = 0; si < StreamCount; si++) {
      if (!pStreams[si].Enable) continue;
      TopazVideoProcessorInputView *inV = (TopazVideoProcessorInputView *)pStreams[si].hInputSurface.pDrvPrivate;
      if (!inV || !inV->pRes || !inV->pRes->resource) continue;
      Resource *srcRes = inV->pRes;

      /* Dual-plane NV12 / P010 -> BGRA8 / RGBA8 / BGRX8 */
      if (srcRes->uv_resource &&
          (srcRes->Format == DXGI_FORMAT_NV12 || srcRes->Format == DXGI_FORMAT_P010) &&
          !dstRes->uv_resource) {
         UINT srcW = srcRes->resource->width0;
         UINT srcH = srcRes->resource->height0;
         UINT dstW = dstRes->resource->width0;
         UINT dstH = dstRes->resource->height0;
         bool is10 = (srcRes->Format == DXGI_FORMAT_P010);
         bool isBgra = (dstRes->Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
                        dstRes->Format == DXGI_FORMAT_B8G8R8X8_UNORM ||
                        dstRes->Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);

         struct pipe_box yBox, uvBox, dstBox;
         u_box_2d_zslice(0, 0, (int)inV->firstArraySlice, (int)srcW, (int)srcH, &yBox);
         u_box_2d_zslice(0, 0, (int)inV->firstArraySlice, (int)((srcW + 1u) / 2u), (int)((srcH + 1u) / 2u), &uvBox);
         u_box_2d_zslice(0, 0, (int)outV->firstArraySlice, (int)dstW, (int)dstH, &dstBox);

         struct pipe_transfer *trY = NULL, *trUV = NULL, *trD = NULL;
         const uint8_t *yPtr = (const uint8_t *)pipe->texture_map(pipe, srcRes->resource, 0, PIPE_MAP_READ, &yBox, &trY);
         const uint8_t *uvPtr = (const uint8_t *)pipe->texture_map(pipe, srcRes->uv_resource, 0, PIPE_MAP_READ, &uvBox, &trUV);
         uint8_t *dPtr = (uint8_t *)pipe->texture_map(pipe, dstRes->resource, 0, PIPE_MAP_WRITE | PIPE_MAP_DISCARD_RANGE, &dstBox, &trD);

         if (yPtr && uvPtr && dPtr) {
            bool bt709 = (si < 4u) ? vp->bt709[si] : true;
            bool fullRange = (si < 4u) ? vp->fullRange[si] : false;
            bool isRgb10A2 = (dstRes->Format == DXGI_FORMAT_R10G10B10A2_UNORM);
            int sx0 = (si < 4u && vp->hasSrcRect[si]) ? (int)vp->srcRect[si].left : 0;
            int sy0 = (si < 4u && vp->hasSrcRect[si]) ? (int)vp->srcRect[si].top : 0;
            int sw  = (si < 4u && vp->hasSrcRect[si]) ? (int)(vp->srcRect[si].right - vp->srcRect[si].left) : (int)srcW;
            int sh  = (si < 4u && vp->hasSrcRect[si]) ? (int)(vp->srcRect[si].bottom - vp->srcRect[si].top) : (int)srcH;
            int dx0 = (si < 4u && vp->hasDstRect[si]) ? (int)vp->dstRect[si].left : 0;
            int dy0 = (si < 4u && vp->hasDstRect[si]) ? (int)vp->dstRect[si].top : 0;
            int dw  = (si < 4u && vp->hasDstRect[si]) ? (int)(vp->dstRect[si].right - vp->dstRect[si].left) : (int)dstW;
            int dh  = (si < 4u && vp->hasDstRect[si]) ? (int)(vp->dstRect[si].bottom - vp->dstRect[si].top) : (int)dstH;
            if (sx0 < 0) sx0 = 0;
            if (sy0 < 0) sy0 = 0;
            if (sw <= 0 || sx0 + sw > (int)srcW) sw = (int)srcW - sx0;
            if (sh <= 0 || sy0 + sh > (int)srcH) sh = (int)srcH - sy0;
            if (dx0 < 0) dx0 = 0;
            if (dy0 < 0) dy0 = 0;
            if (dw <= 0 || dx0 + dw > (int)dstW) dw = (int)dstW - dx0;
            if (dh <= 0 || dy0 + dh > (int)dstH) dh = (int)dstH - dy0;

            for (int dy = 0; dy < dh; dy++) {
               int sy = sy0 + (int)(((int64_t)dy * sh) / dh);
               uint8_t *dstRow = dPtr + (size_t)(dy0 + dy) * trD->stride + (size_t)dx0 * 4u;
               const uint8_t *yRow = yPtr + (size_t)sy * trY->stride;
               const uint8_t *uvRow = uvPtr + (size_t)(sy >> 1) * trUV->stride;
               for (int dx = 0; dx < dw; dx++) {
                  int sx = sx0 + (int)(((int64_t)dx * sw) / dw);
                  int Y, U, V;
                  if (is10) {
                     Y = ((const uint16_t *)yRow)[sx] >> 6;          /* 10-bit [0..1023] */
                     U = ((const uint16_t *)uvRow)[(sx & ~1)] >> 6;
                     V = ((const uint16_t *)uvRow)[(sx & ~1) + 1] >> 6;
                  } else {
                     Y = yRow[sx] << 2;                              /* 10-bit [0..1020] */
                     U = uvRow[(sx & ~1)] << 2;
                     V = uvRow[(sx & ~1) + 1] << 2;
                  }
                  int c = fullRange ? Y : (Y - 64);
                  if (c < 0) c = 0;
                  int d = U - 512;
                  int e = V - 512;
                  int r10, g10, b10;
                  if (fullRange) {
                     if (bt709) {
                        r10 = c + ((403 * e + 128) >> 8);
                        g10 = c - ((48 * d + 120 * e + 128) >> 8);
                        b10 = c + ((475 * d + 128) >> 8);
                     } else {
                        r10 = c + ((359 * e + 128) >> 8);
                        g10 = c - ((88 * d + 183 * e + 128) >> 8);
                        b10 = c + ((454 * d + 128) >> 8);
                     }
                  } else if (bt709) {
                     r10 = (298 * c + 459 * e + 128) >> 8;
                     g10 = (298 * c - 55 * d - 136 * e + 128) >> 8;
                     b10 = (298 * c + 541 * d + 128) >> 8;
                  } else {
                     r10 = (298 * c + 409 * e + 128) >> 8;
                     g10 = (298 * c - 100 * d - 208 * e + 128) >> 8;
                     b10 = (298 * c + 516 * d + 128) >> 8;
                  }
                  if (r10 < 0) r10 = 0; else if (r10 > 1023) r10 = 1023;
                  if (g10 < 0) g10 = 0; else if (g10 > 1023) g10 = 1023;
                  if (b10 < 0) b10 = 0; else if (b10 > 1023) b10 = 1023;
                  if (isRgb10A2) {
                     ((uint32_t *)dstRow)[dx] = (uint32_t)r10 | ((uint32_t)g10 << 10) |
                                                ((uint32_t)b10 << 20) | (3u << 30);
                  } else if (isBgra) {
                     dstRow[dx * 4 + 0] = (uint8_t)(b10 >> 2);
                     dstRow[dx * 4 + 1] = (uint8_t)(g10 >> 2);
                     dstRow[dx * 4 + 2] = (uint8_t)(r10 >> 2);
                     dstRow[dx * 4 + 3] = 255;
                  } else {
                     dstRow[dx * 4 + 0] = (uint8_t)(r10 >> 2);
                     dstRow[dx * 4 + 1] = (uint8_t)(g10 >> 2);
                     dstRow[dx * 4 + 2] = (uint8_t)(b10 >> 2);
                     dstRow[dx * 4 + 3] = 255;
                  }
               }
            }
         }
         if (trD) pipe_texture_unmap(pipe, trD);
         if (trUV) pipe_texture_unmap(pipe, trUV);
         if (trY) pipe_texture_unmap(pipe, trY);
      } else if (!srcRes->uv_resource && !dstRes->uv_resource) {
         /* GPU hardware blit for RGB -> RGB */
         struct pipe_blit_info bi;
         memset(&bi, 0, sizeof(bi));
         bi.src.resource = srcRes->resource;
         bi.src.format = srcRes->resource->format;
         bi.src.box.z = (int)inV->firstArraySlice;
         bi.src.box.width = (int)srcRes->resource->width0;
         bi.src.box.height = (int)srcRes->resource->height0;
         bi.src.box.depth = 1;
         bi.dst.resource = dstRes->resource;
         bi.dst.format = dstRes->resource->format;
         bi.dst.box.z = (int)outV->firstArraySlice;
         bi.dst.box.width = (int)dstRes->resource->width0;
         bi.dst.box.height = (int)dstRes->resource->height0;
         bi.dst.box.depth = 1;
         bi.mask = PIPE_MASK_RGBA;
         bi.filter = PIPE_TEX_FILTER_LINEAR;
         pipe->blit(pipe, &bi);
      }
   }
   return S_OK;
}

static SIZE_T APIENTRY VP_CalcPrivateInputViewSize(D3D10DDI_HDEVICE d, const D3D11_1DDIARG_CREATEVIDEOPROCESSORINPUTVIEW *p) { (void)d;(void)p; return sizeof(TopazVideoProcessorInputView); }
static HRESULT APIENTRY VP_CreateInputView(D3D10DDI_HDEVICE d, const D3D11_1DDIARG_CREATEVIDEOPROCESSORINPUTVIEW *p,
                                           D3D11_1DDI_HVIDEOPROCESSORINPUTVIEW h, D3D11_1DDI_HRTVIDEOPROCESSORINPUTVIEW rt)
{
   (void)d; (void)rt;
   if (!p || !h.pDrvPrivate) return E_INVALIDARG;
   TopazVideoProcessorInputView *v = (TopazVideoProcessorInputView *)h.pDrvPrivate;
   v->pRes = CastResource(p->hDrvResource);
   v->mipSlice = p->MipSlice;
   v->firstArraySlice = p->FirstArraySlice;
   v->arraySize = p->ArraySize ? p->ArraySize : 1u;
   return S_OK;
}
static VOID APIENTRY VP_DestroyInputView(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSORINPUTVIEW h) { (void)d;(void)h; }

static SIZE_T APIENTRY VP_CalcPrivateOutputViewSize(D3D10DDI_HDEVICE d, const D3D11_1DDIARG_CREATEVIDEOPROCESSOROUTPUTVIEW *p) { (void)d;(void)p; return sizeof(TopazVideoProcessorOutputView); }
static HRESULT APIENTRY VP_CreateOutputView(D3D10DDI_HDEVICE d, const D3D11_1DDIARG_CREATEVIDEOPROCESSOROUTPUTVIEW *p,
                                            D3D11_1DDI_HVIDEOPROCESSOROUTPUTVIEW h, D3D11_1DDI_HRTVIDEOPROCESSOROUTPUTVIEW rt)
{
   (void)d; (void)rt;
   if (!p || !h.pDrvPrivate) return E_INVALIDARG;
   TopazVideoProcessorOutputView *v = (TopazVideoProcessorOutputView *)h.pDrvPrivate;
   v->pRes = CastResource(p->hDrvResource);
   v->mipSlice = p->MipSlice;
   v->firstArraySlice = p->FirstArraySlice;
   v->arraySize = p->ArraySize ? p->ArraySize : 1u;
   return S_OK;
}
static VOID APIENTRY VP_DestroyOutputView(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSOROUTPUTVIEW h) { (void)d;(void)h; }
static VOID APIENTRY VP_InputViewHazard(D3D10DDI_HDEVICE d, D3D11_1DDI_HVIDEOPROCESSORINPUTVIEW v, D3D10DDI_HRESOURCE r) { (void)d;(void)v;(void)r; }

/* =========================================================================
 * Content Protection / Crypto / Authenticated Channel (non-NULL E_NOTIMPL)
 * ========================================================================= */

static HRESULT APIENTRY CP_GetCaps(D3D10DDI_HDEVICE d, const GUID *c, const GUID *p, D3D11_1DDI_VIDEO_CONTENT_PROTECTION_CAPS *caps)
{ (void)d;(void)c;(void)p; if (caps) memset(caps, 0, sizeof(*caps)); return S_OK; }
static HRESULT APIENTRY CP_GetKeyExType(D3D10DDI_HDEVICE d, const GUID *c, const GUID *p, UINT i, GUID *k)
{ (void)d;(void)c;(void)p;(void)i;(void)k; return E_NOTIMPL; }
static SIZE_T APIENTRY CP_CalcCryptoSize(D3D10DDI_HDEVICE d, const D3D11_1DDIARG_CREATECRYPTOSESSION *p) { (void)d;(void)p; return 16; }
static HRESULT APIENTRY CP_CreateCrypto(D3D10DDI_HDEVICE d, const D3D11_1DDIARG_CREATECRYPTOSESSION *p, D3D11_1DDI_HCRYPTOSESSION h, D3D11_1DDI_HRTCRYPTOSESSION rt) { (void)d;(void)p;(void)h;(void)rt; return E_NOTIMPL; }
static VOID APIENTRY CP_DestroyCrypto(D3D10DDI_HDEVICE d, D3D11_1DDI_HCRYPTOSESSION h) { (void)d;(void)h; }
static VOID APIENTRY CP_GetCertSize(D3D10DDI_HDEVICE d, const D3D11_1DDI_CERTIFICATE_INFO *i, UINT *s) { (void)d;(void)i; if (s) *s = 0; }
static VOID APIENTRY CP_GetCert(D3D10DDI_HDEVICE d, const D3D11_1DDI_CERTIFICATE_INFO *i, UINT s, BYTE *b) { (void)d;(void)i;(void)s;(void)b; }
static HRESULT APIENTRY CP_NegCryptoKeyEx(D3D10DDI_HDEVICE d, D3D11_1DDI_HCRYPTOSESSION h, UINT s, BYTE *b) { (void)d;(void)h;(void)s;(void)b; return E_NOTIMPL; }
static VOID APIENTRY CP_EncBlt(D3D10DDI_HDEVICE d, D3D11_1DDI_HCRYPTOSESSION h, D3D10DDI_HRESOURCE s, D3D10DDI_HRESOURCE dst, UINT ivs, const VOID *iv) { (void)d;(void)h;(void)s;(void)dst;(void)ivs;(void)iv; }
static VOID APIENTRY CP_DecBlt(D3D10DDI_HDEVICE d, D3D11_1DDI_HCRYPTOSESSION h, D3D10DDI_HRESOURCE s, D3D10DDI_HRESOURCE dst, const D3D11_1DDI_ENCRYPTED_BLOCK_INFO *bi, UINT cks, const VOID *ck, UINT ivs, const VOID *iv) { (void)d;(void)h;(void)s;(void)dst;(void)bi;(void)cks;(void)ck;(void)ivs;(void)iv; }
static VOID APIENTRY CP_StartKeyRef(D3D10DDI_HDEVICE d, D3D11_1DDI_HCRYPTOSESSION h, UINT sz, VOID *r) { (void)d;(void)h;(void)sz;(void)r; }
static VOID APIENTRY CP_FinishKeyRef(D3D10DDI_HDEVICE d, D3D11_1DDI_HCRYPTOSESSION h) { (void)d;(void)h; }
static VOID APIENTRY CP_GetEncBltKey(D3D10DDI_HDEVICE d, D3D11_1DDI_HCRYPTOSESSION h, UINT sz, VOID *k) { (void)d;(void)h;(void)sz;(void)k; }
static SIZE_T APIENTRY CP_CalcAuthSize(D3D10DDI_HDEVICE d, const D3D11_1DDIARG_CREATEAUTHENTICATEDCHANNEL *p) { (void)d;(void)p; return 16; }
static HRESULT APIENTRY CP_CreateAuth(D3D10DDI_HDEVICE d, D3D11_1DDIARG_CREATEAUTHENTICATEDCHANNEL *p, D3D11_1DDI_HAUTHCHANNEL h, D3D11_1DDI_HRTAUTHCHANNEL rt) { (void)d;(void)p;(void)h;(void)rt; return E_NOTIMPL; }
static VOID APIENTRY CP_DestroyAuth(D3D10DDI_HDEVICE d, D3D11_1DDI_HAUTHCHANNEL h) { (void)d;(void)h; }
static HRESULT APIENTRY CP_NegAuthKeyEx(D3D10DDI_HDEVICE d, D3D11_1DDI_HAUTHCHANNEL h, UINT s, VOID *p) { (void)d;(void)h;(void)s;(void)p; return E_NOTIMPL; }
static HRESULT APIENTRY CP_QueryAuth(D3D10DDI_HDEVICE d, D3D11_1DDI_HAUTHCHANNEL h, UINT is, const VOID *ip, UINT os, VOID *op) { (void)d;(void)h;(void)is;(void)ip;(void)os;(void)op; return E_NOTIMPL; }
static HRESULT APIENTRY CP_ConfigAuth(D3D10DDI_HDEVICE d, D3D11_1DDI_HAUTHCHANNEL h, UINT is, const VOID *ip, D3D11_1DDI_AUTHENTICATED_CONFIGURE_OUTPUT *op) { (void)d;(void)h;(void)is;(void)ip;(void)op; return E_NOTIMPL; }
static HRESULT APIENTRY CP_DecGetHandle(D3D10DDI_HDEVICE d, D3D11_1DDI_HDECODE h, HANDLE *out)
{
   (void)d;
   TopazVideoDecoder *dec = (TopazVideoDecoder *)h.pDrvPrivate;
   if (out) *out = dec ? dec->hDev : NULL;
   return S_OK;
}
static HRESULT APIENTRY CP_CryptoGetHandle(D3D10DDI_HDEVICE d, D3D11_1DDI_HCRYPTOSESSION h, HANDLE *out) { (void)d;(void)h; if (out) *out = NULL; return E_NOTIMPL; }
static VOID APIENTRY CP_GetCaptureHandle(D3D10DDI_HDEVICE d, D3D11_1DDI_GETCAPTUREHANDLEDATA *p)
{ (void)d; if (p) { p->hAllocation = 0; p->DataOffset = 0; p->DataSize = 0; } }

/* =========================================================================
 * Populate ALL 81 D3D11_1DDI_VIDEODEVICEFUNCS & RetrieveSubObject Hook
 * ========================================================================= */

void
TopazFillVideoDeviceFuncs(D3D11_1DDI_VIDEODEVICEFUNCS *v)
{
   v->pfnGetVideoDecoderProfileCount = Video_GetDecoderProfileCount;
   v->pfnGetVideoDecoderProfile = Video_GetDecoderProfile;
   v->pfnCheckVideoDecoderFormat = Video_CheckDecoderFormat;
   v->pfnGetVideoDecoderConfigCount = Video_GetDecoderConfigCount;
   v->pfnGetVideoDecoderConfig = Video_GetDecoderConfig;
   v->pfnGetVideoDecoderBufferTypeCount = Video_GetDecoderBufferTypeCount;
   v->pfnGetVideoDecoderBufferInfo = Video_GetDecoderBufferInfo;
   v->pfnCalcPrivateVideoDecoderSize = Video_CalcPrivateDecoderSize;
   v->pfnCreateVideoDecoder = Video_CreateDecoder;
   v->pfnDestroyVideoDecoder = Video_DestroyDecoder;
   v->pfnVideoDecoderExtension = Video_DecoderExtension;
   v->pfnVideoDecoderBeginFrame = Video_DecoderBeginFrame;
   v->pfnVideoDecoderEndFrame = Video_DecoderEndFrame;
   v->pfnVideoDecoderSubmitBuffers = Video_DecoderSubmitBuffers;

   v->pfnCalcPrivateVideoProcessorEnumSize = VP_CalcPrivateEnumSize;
   v->pfnCreateVideoProcessorEnum = VP_CreateEnum;
   v->pfnDestroyVideoProcessorEnum = VP_DestroyEnum;
   v->pfnCheckVideoProcessorFormat = VP_CheckFormat;
   v->pfnGetVideoProcessorCaps = VP_GetCaps;
   v->pfnGetVideoProcessorRateConversionCaps = VP_GetRateConversionCaps;
   v->pfnGetVideoProcessorCustomRate = VP_GetCustomRate;
   v->pfnGetVideoProcessorFilterRange = VP_GetFilterRange;
   v->pfnCalcPrivateVideoProcessorSize = VP_CalcPrivateSize;
   v->pfnCreateVideoProcessor = VP_Create;
   v->pfnDestroyVideoProcessor = VP_Destroy;
   v->pfnVideoProcessorSetOutputTargetRect = VP_SetOutputTargetRect;
   v->pfnVideoProcessorSetOutputBackgroundColor = VP_SetOutputBgColor;
   v->pfnVideoProcessorSetOutputColorSpace = VP_SetOutputColorSpace;
   v->pfnVideoProcessorSetOutputAlphaFillMode = VP_SetOutputAlphaFillMode;
   v->pfnVideoProcessorSetOutputConstriction = VP_SetOutputConstriction;
   v->pfnVideoProcessorSetOutputStereoMode = VP_SetOutputStereoMode;
   v->pfnVideoProcessorSetOutputExtension = VP_SetOutputExt;
   v->pfnVideoProcessorGetOutputExtension = VP_GetOutputExt;
   v->pfnVideoProcessorSetStreamFrameFormat = VP_SetStreamFrameFormat;
   v->pfnVideoProcessorSetStreamColorSpace = VP_SetStreamColorSpace;
   v->pfnVideoProcessorSetStreamOutputRate = VP_SetStreamOutputRate;
   v->pfnVideoProcessorSetStreamSourceRect = VP_SetStreamSourceRect;
   v->pfnVideoProcessorSetStreamDestRect = VP_SetStreamDestRect;
   v->pfnVideoProcessorSetStreamAlpha = VP_SetStreamAlpha;
   v->pfnVideoProcessorSetStreamPalette = VP_SetStreamPalette;
   v->pfnVideoProcessorSetStreamPixelAspectRatio = VP_SetStreamPAR;
   v->pfnVideoProcessorSetStreamLumaKey = VP_SetStreamLumaKey;
   v->pfnVideoProcessorSetStreamStereoFormat = VP_SetStreamStereoFmt;
   v->pfnVideoProcessorSetStreamAutoProcessingMode = VP_SetStreamAutoProc;
   v->pfnVideoProcessorSetStreamFilter = VP_SetStreamFilter;
   v->pfnVideoProcessorSetStreamExtension = VP_SetStreamExt;
   v->pfnVideoProcessorGetStreamExtension = VP_GetStreamExt;
   v->pfnVideoProcessorBlt = VP_Blt;

   v->pfnCalcPrivateVideoDecoderOutputViewSize = Video_CalcPrivateDecoderOutputViewSize;
   v->pfnCreateVideoDecoderOutputView = Video_CreateDecoderOutputView;
   v->pfnDestroyVideoDecoderOutputView = Video_DestroyDecoderOutputView;
   v->pfnCalcPrivateVideoProcessorInputViewSize = VP_CalcPrivateInputViewSize;
   v->pfnCreateVideoProcessorInputView = VP_CreateInputView;
   v->pfnDestroyVideoProcessorInputView = VP_DestroyInputView;
   v->pfnCalcPrivateVideoProcessorOutputViewSize = VP_CalcPrivateOutputViewSize;
   v->pfnCreateVideoProcessorOutputView = VP_CreateOutputView;
   v->pfnDestroyVideoProcessorOutputView = VP_DestroyOutputView;
   v->pfnVideoProcessorInputViewReadAfterWriteHazard = VP_InputViewHazard;

   v->pfnGetContentProtectionCaps = CP_GetCaps;
   v->pfnGetCryptoKeyExchangeType = CP_GetKeyExType;
   v->pfnCalcPrivateCryptoSessionSize = CP_CalcCryptoSize;
   v->pfnCreateCryptoSession = CP_CreateCrypto;
   v->pfnDestroyCryptoSession = CP_DestroyCrypto;
   v->pfnGetCertificateSize = CP_GetCertSize;
   v->pfnGetCertificate = CP_GetCert;
   v->pfnNegotiateCryptoSessionKeyExchange = CP_NegCryptoKeyEx;
   v->pfnEncryptionBlt = CP_EncBlt;
   v->pfnDecryptionBlt = CP_DecBlt;
   v->pfnStartSessionKeyRefresh = CP_StartKeyRef;
   v->pfnFinishSessionKeyRefresh = CP_FinishKeyRef;
   v->pfnGetEncryptionBltKey = CP_GetEncBltKey;
   v->pfnCalcPrivateAuthenticatedChannelSize = CP_CalcAuthSize;
   v->pfnCreateAuthenticatedChannel = CP_CreateAuth;
   v->pfnDestroyAuthenticatedChannel = CP_DestroyAuth;
   v->pfnNegotiateAuthenticatedChannelKeyExchange = CP_NegAuthKeyEx;
   v->pfnQueryAuthenticatedChannel = CP_QueryAuth;
   v->pfnConfigureAuthenticatedChannel = CP_ConfigAuth;
   v->pfnVideoDecoderGetHandle = CP_DecGetHandle;
   v->pfnCryptoSessionGetHandle = CP_CryptoGetHandle;
   v->pfnVideoProcessorSetStreamRotation = VP_SetStreamRotation;
   v->pfnGetCaptureHandle = CP_GetCaptureHandle;
}

HRESULT APIENTRY
TopazRetrieveSubObject(
   D3D10DDI_HDEVICE hDevice,
   UINT32 SubDeviceID,
   SIZE_T ParamSize,
   void *pParams,
   SIZE_T OutputParamSize,
   void *pOutputParamsBuffer)
{
   (void)hDevice; (void)ParamSize; (void)pParams;
   if (SubDeviceID == D3D11_1DDI_VIDEO_FUNCTIONS) {
      if (!pOutputParamsBuffer || OutputParamSize < sizeof(D3D11_1DDI_VIDEODEVICEFUNCS)) {
         TopazBootTrace("d3d11video: RetrieveSubObject(VIDEO) bad size=%zu\n", (size_t)OutputParamSize);
         return E_INVALIDARG;
      }
      TopazFillVideoDeviceFuncs((D3D11_1DDI_VIDEODEVICEFUNCS *)pOutputParamsBuffer);
      TopazBootTrace("d3d11video: RetrieveSubObject(D3D11_1DDI_VIDEO_FUNCTIONS) -> S_OK\n");
      return S_OK;
   }
   TopazBootTrace("d3d11video: RetrieveSubObject(id=%u sz=%zu) -> E_NOTIMPL\n",
                  (unsigned)SubDeviceID, (size_t)OutputParamSize);
   return E_NOTIMPL;
}
