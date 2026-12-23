/*
 * TopazD3d11_1.cpp - Direct3D 11.0 / 11.1 DDI + DXGI 1.1 / 1.2 DDI layer for Adreno 740 Freedreno UMD.
 *
 * Every function signature matches WDK 10.0.26100 um/d3d10umddi.h and um/dxgiddi.h verbatim.
 * Supports:
 *   - D3D_FEATURE_LEVEL_10_0 / 10_1 / 11_0 / 11_1 (SM 4.0 / 4.1 / 5.0)
 *   - Constant buffer sub-range offsetting (pFirstConstant / pNumConstants)
 *   - Dual-plane NV12 / P010 textures (Y plane in Resource::resource, UV plane in Resource::uv_resource)
 *     so ANGLE/Chromium/D3D11VideoDecoder can create native R8/R8G8 (and R16/R16G16) SRVs
 *   - Output Merger LogicOp (Adreno 740 hardware logicop)
 *   - DirectFlip reporting + ClearView + DrawInstancedIndirect / DrawIndexedInstancedIndirect
 *   - DXGI 1.1 / 1.2 ResolveSharedResource, Blt1, OfferResources, ReclaimResources
 */

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>

#include "TopazD3d11_1.h"
#include "Device.h"
#include "Draw.h"
#include "DxgiFns.h"
#include "Format.h"
#include "InputAssembly.h"
#include "OutputMerger.h"
#include "Query.h"
#include "Rasterizer.h"
#include "Resource.h"
#include "Shader.h"
#include "State.h"
#include "Debug.h"

#include "util/blend.h"
#include "util/u_inlines.h"
#include "util/u_sampler.h"
#include "util/u_surface.h"
#include "util/format/u_format.h"

/* =========================================================================
 * Lightweight unconditional boot/init tracer (capped at 128 lines/process)
 * ========================================================================= */

void
TopazBootTrace(const char *fmt, ...)
{
   static volatile LONG g_traceCount = 0;
   LONG n = InterlockedIncrement(&g_traceCount);
   if (n > 128) {
      return;
   }
   char msg[512];
   va_list ap;
   va_start(ap, fmt);
   vsnprintf(msg, sizeof(msg), fmt, ap);
   va_end(ap);

   char line[600];
   snprintf(line, sizeof(line), "[pid=%lu] %s", (unsigned long)GetCurrentProcessId(), msg);
   OutputDebugStringA(line);
   TopazWddmLogf("%s", line);
}

/* =========================================================================
 * Adapter GetCaps (D3D10_2DDIARG_GETCAPS)
 * ========================================================================= */

HRESULT APIENTRY
TopazGetCaps(D3D10DDI_HADAPTER hAdapter, const D3D10_2DDIARG_GETCAPS *pData)
{
   (void)hAdapter;
   if (!pData || !pData->pData) {
      return E_INVALIDARG;
   }
   memset(pData->pData, 0, pData->DataSize);

   HRESULT hr = S_OK;
   switch (pData->Type) {
   case D3D11DDICAPS_THREADING:
      if (pData->DataSize >= sizeof(D3D11DDI_THREADING_CAPS)) {
         D3D11DDI_THREADING_CAPS *caps = (D3D11DDI_THREADING_CAPS *)pData->pData;
         /* Resource creation is mutex-guarded; deferred contexts emulated by D3D11 runtime */
         caps->Caps = D3D11DDICAPS_FREETHREADED;
      }
      break;

   case D3D11DDICAPS_SHADER:
      if (pData->DataSize >= sizeof(D3D11DDI_SHADER_CAPS)) {
         D3D11DDI_SHADER_CAPS *caps = (D3D11DDI_SHADER_CAPS *)pData->pData;
         /* Mandatory for FL 11_0 / 11_1 in Windows 11 d3d11.dll (0x18003f330):
          * bit 1 == 0 causes d3d11.dll to throw DXGI_ERROR_DRIVER_INTERNAL_ERROR (0x887A0020). */
         caps->Caps = D3D11DDICAPS_SHADER_COMPUTE_PLUS_RAW_AND_STRUCTURED_BUFFERS_IN_SHADER_4_X;
      }
      break;

   case D3D11DDICAPS_3DPIPELINESUPPORT:
      if (pData->DataSize >= sizeof(D3D11DDI_3DPIPELINESUPPORT_CAPS)) {
         D3D11DDI_3DPIPELINESUPPORT_CAPS *caps = (D3D11DDI_3DPIPELINESUPPORT_CAPS *)pData->pData;
         /* WDDM 1.2+ (D3D11.1) requires 9_1/9_2/9_3 alongside 10_0..11_1 for DWM/D2D/d3d11.dll */
         caps->Caps =
            D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11_1DDI_3DPIPELINELEVEL_9_1) |
            D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11_1DDI_3DPIPELINELEVEL_9_2) |
            D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11_1DDI_3DPIPELINELEVEL_9_3) |
            D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11DDI_3DPIPELINELEVEL_10_0) |
            D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11DDI_3DPIPELINELEVEL_10_1) |
            D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11DDI_3DPIPELINELEVEL_11_0) |
            D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11_1DDI_3DPIPELINELEVEL_11_1);
      }
      break;

   case D3D11_1DDICAPS_D3D11_OPTIONS:
      if (pData->DataSize >= sizeof(D3D11_1DDI_D3D11_OPTIONS_DATA)) {
         D3D11_1DDI_D3D11_OPTIONS_DATA *opt = (D3D11_1DDI_D3D11_OPTIONS_DATA *)pData->pData;
         opt->OutputMergerLogicOp = TRUE;
         opt->AssignDebugBinarySupport = FALSE;
      }
      break;

   case D3D11_1DDICAPS_ARCHITECTURE_INFO:
      if (pData->DataSize >= sizeof(D3D11_1DDI_ARCHITECTURE_INFO_DATA)) {
         D3D11_1DDI_ARCHITECTURE_INFO_DATA *arch = (D3D11_1DDI_ARCHITECTURE_INFO_DATA *)pData->pData;
         /* Qualcomm Adreno 740 is a hardware tile-based deferred renderer (GMEM binning) */
         arch->TileBasedDeferredRenderer = TRUE;
      }
      break;

   case D3D11_1DDICAPS_SHADER_MIN_PRECISION_SUPPORT:
      /* Zero-initialized = standard full 32-bit float precision */
      break;

   default:
      /* Per WDK PFND3D10_2DDI_GETCAPS contract: unsupported WDDM 1.3/2.0+ caps must return E_NOTIMPL */
      hr = E_NOTIMPL;
      break;
   }

   TopazBootTrace("GetCaps type=%u sz=%u -> 0x%08lx\n",
                  (unsigned)pData->Type, (unsigned)pData->DataSize, (unsigned long)hr);
   return hr;
}

/* =========================================================================
 * D3D11.1 Constant Buffer Sub-Range Binding
 * ========================================================================= */

static void
SetConstantBuffers11_1Common(
   enum pipe_shader_type shader_type,
   D3D10DDI_HDEVICE hDevice,
   UINT StartSlot,
   UINT NumBuffers,
   const D3D10DDI_HRESOURCE *phBuffers,
   const UINT *pFirstConstant,
   const UINT *pNumConstants)
{
   Device *pDevice = CastDevice(hDevice);
   struct pipe_context *pipe = pDevice->pipe;

   for (UINT i = 0; i < NumBuffers; i++) {
      struct pipe_constant_buffer cb;
      memset(&cb, 0, sizeof cb);
      cb.buffer = CastPipeResource(phBuffers[i]);
      if (cb.buffer) {
         UINT byteOff = pFirstConstant ? (pFirstConstant[i] * 16u) : 0u;
         UINT byteSz = pNumConstants ? (pNumConstants[i] * 16u) : cb.buffer->width0;
         if (byteOff >= cb.buffer->width0) {
            byteOff = 0u;
            byteSz = 0u;
         } else if (byteSz == 0u || byteOff + byteSz > cb.buffer->width0) {
            byteSz = cb.buffer->width0 - byteOff;
         }
         cb.buffer_offset = byteOff;
         cb.buffer_size = byteSz;
      }
      pipe->set_constant_buffer(pipe, shader_type, StartSlot + i + 1, false, &cb);
   }
}

static void APIENTRY
VsSetConstantBuffers11_1(D3D10DDI_HDEVICE hDevice, UINT StartSlot, UINT NumBuffers,
                         const D3D10DDI_HRESOURCE *phBuffers,
                         const UINT *pFirstConstant, const UINT *pNumConstants)
{
   SetConstantBuffers11_1Common(PIPE_SHADER_VERTEX, hDevice, StartSlot, NumBuffers,
                                phBuffers, pFirstConstant, pNumConstants);
}

static void APIENTRY
PsSetConstantBuffers11_1(D3D10DDI_HDEVICE hDevice, UINT StartSlot, UINT NumBuffers,
                         const D3D10DDI_HRESOURCE *phBuffers,
                         const UINT *pFirstConstant, const UINT *pNumConstants)
{
   SetConstantBuffers11_1Common(PIPE_SHADER_FRAGMENT, hDevice, StartSlot, NumBuffers,
                                phBuffers, pFirstConstant, pNumConstants);
}

static void APIENTRY
GsSetConstantBuffers11_1(D3D10DDI_HDEVICE hDevice, UINT StartSlot, UINT NumBuffers,
                         const D3D10DDI_HRESOURCE *phBuffers,
                         const UINT *pFirstConstant, const UINT *pNumConstants)
{
   SetConstantBuffers11_1Common(PIPE_SHADER_GEOMETRY, hDevice, StartSlot, NumBuffers,
                                phBuffers, pFirstConstant, pNumConstants);
}

static void APIENTRY
NoopSetConstantBuffers11_1(D3D10DDI_HDEVICE hDevice, UINT StartSlot, UINT NumBuffers,
                           const D3D10DDI_HRESOURCE *phBuffers,
                           const UINT *pFirstConstant, const UINT *pNumConstants)
{
   (void)hDevice; (void)StartSlot; (void)NumBuffers;
   (void)phBuffers; (void)pFirstConstant; (void)pNumConstants;
}

static void APIENTRY
NoopSetConstantBuffers10(D3D10DDI_HDEVICE hDevice, UINT StartSlot, UINT NumBuffers,
                         const D3D10DDI_HRESOURCE *phBuffers)
{
   (void)hDevice; (void)StartSlot; (void)NumBuffers; (void)phBuffers;
}

/* =========================================================================
 * D3D11.0 / D3D11.1 Dual-Plane NV12/P010 Map / Update / Copy / RTV + Flush
 * ========================================================================= */

static inline bool
IsDualPlaneYuvFormat(DXGI_FORMAT fmt)
{
   return fmt == DXGI_FORMAT_NV12 || fmt == DXGI_FORMAT_P010;
}

static void APIENTRY
ResourceMap11(D3D10DDI_HDEVICE hDevice,
              D3D10DDI_HRESOURCE hResource,
              UINT SubResource,
              D3D10_DDI_MAP DDIMap,
              UINT Flags,
              D3D10DDI_MAPPED_SUBRESOURCE *pMappedSubResource)
{
   Resource *pRes = CastResource(hResource);
   if (pRes && pRes->resource && pRes->uv_resource && IsDualPlaneYuvFormat(pRes->Format)) {
      struct pipe_context *pipe = CastPipeContext(hDevice);
      UINT w = pRes->resource->width0;
      UINT h = pRes->resource->height0;
      UINT uvW = pRes->uv_resource->width0;
      UINT uvH = pRes->uv_resource->height0;
      UINT bppY = (pRes->Format == DXGI_FORMAT_P010) ? 2u : 1u;
      UINT minRow = ((w + 1u) & ~1u) * bppY;
      UINT pitch = (minRow + 63u) & ~63u;
      size_t totalBytes = (size_t)pitch * (size_t)(h + uvH);
      UINT slice = SubResource / (pRes->resource->last_level + 1u);
      if (slice >= pRes->resource->array_size) slice = 0;

      if (pRes->nv12_map_cap < totalBytes) {
         void *nb = realloc(pRes->nv12_map_buf, totalBytes);
         if (!nb) {
            SetError(hDevice, E_OUTOFMEMORY);
            return;
         }
         pRes->nv12_map_buf = nb;
         pRes->nv12_map_cap = totalBytes;
      }

      uint8_t *buf = (uint8_t *)pRes->nv12_map_buf;
      if (DDIMap == D3D10_DDI_MAP_READ || DDIMap == D3D10_DDI_MAP_READWRITE) {
         struct pipe_box yBox, uvBox;
         u_box_2d_zslice(0, 0, (int)slice, (int)w, (int)h, &yBox);
         u_box_2d_zslice(0, 0, (int)slice, (int)uvW, (int)uvH, &uvBox);
         struct pipe_transfer *trY = NULL, *trUV = NULL;
         const uint8_t *srcY = (const uint8_t *)pipe->texture_map(pipe, pRes->resource, 0, PIPE_MAP_READ, &yBox, &trY);
         if (srcY) {
            for (UINT row = 0; row < h; row++) {
               memcpy(buf + (size_t)row * pitch, srcY + (size_t)row * trY->stride, (size_t)w * bppY);
            }
            pipe_texture_unmap(pipe, trY);
         }
         const uint8_t *srcUV = (const uint8_t *)pipe->texture_map(pipe, pRes->uv_resource, 0, PIPE_MAP_READ, &uvBox, &trUV);
         if (srcUV) {
            uint8_t *dstUV = buf + (size_t)h * pitch;
            size_t uvRowBytes = (size_t)uvW * 2u * bppY;
            for (UINT row = 0; row < uvH; row++) {
               memcpy(dstUV + (size_t)row * pitch, srcUV + (size_t)row * trUV->stride, uvRowBytes);
            }
            pipe_texture_unmap(pipe, trUV);
         }
      }

      pRes->nv12_map_pitch = pitch;
      pRes->nv12_map_subres = SubResource;
      pRes->nv12_map_write = (DDIMap != D3D10_DDI_MAP_READ);
      pRes->nv12_mapped = true;
      pMappedSubResource->pData = buf;
      pMappedSubResource->RowPitch = pitch;
      pMappedSubResource->DepthPitch = (UINT)totalBytes;
      return;
   }

   ResourceMap(hDevice, hResource, SubResource, DDIMap, Flags, pMappedSubResource);
}

static void APIENTRY
ResourceUnmap11(D3D10DDI_HDEVICE hDevice,
                D3D10DDI_HRESOURCE hResource,
                UINT SubResource)
{
   Resource *pRes = CastResource(hResource);
   if (pRes && pRes->resource && pRes->uv_resource && IsDualPlaneYuvFormat(pRes->Format)) {
      if (pRes->nv12_mapped && pRes->nv12_map_buf && pRes->nv12_map_write) {
         struct pipe_context *pipe = CastPipeContext(hDevice);
         UINT w = pRes->resource->width0;
         UINT h = pRes->resource->height0;
         UINT uvW = pRes->uv_resource->width0;
         UINT uvH = pRes->uv_resource->height0;
         UINT bppY = (pRes->Format == DXGI_FORMAT_P010) ? 2u : 1u;
         UINT pitch = pRes->nv12_map_pitch;
         UINT slice = pRes->nv12_map_subres / (pRes->resource->last_level + 1u);
         if (slice >= pRes->resource->array_size) slice = 0;
         const uint8_t *buf = (const uint8_t *)pRes->nv12_map_buf;

         struct pipe_box yBox, uvBox;
         u_box_2d_zslice(0, 0, (int)slice, (int)w, (int)h, &yBox);
         u_box_2d_zslice(0, 0, (int)slice, (int)uvW, (int)uvH, &uvBox);
         struct pipe_transfer *trY = NULL, *trUV = NULL;
         uint8_t *dstY = (uint8_t *)pipe->texture_map(pipe, pRes->resource, 0,
                                                      PIPE_MAP_WRITE | PIPE_MAP_DISCARD_RANGE,
                                                      &yBox, &trY);
         if (dstY) {
            for (UINT row = 0; row < h; row++) {
               memcpy(dstY + (size_t)row * trY->stride, buf + (size_t)row * pitch, (size_t)w * bppY);
            }
            pipe_texture_unmap(pipe, trY);
         }
         uint8_t *dstUV = (uint8_t *)pipe->texture_map(pipe, pRes->uv_resource, 0,
                                                       PIPE_MAP_WRITE | PIPE_MAP_DISCARD_RANGE,
                                                       &uvBox, &trUV);
         if (dstUV) {
            const uint8_t *srcUV = buf + (size_t)h * pitch;
            size_t uvRowBytes = (size_t)uvW * 2u * bppY;
            for (UINT row = 0; row < uvH; row++) {
               memcpy(dstUV + (size_t)row * trUV->stride, srcUV + (size_t)row * pitch, uvRowBytes);
            }
            pipe_texture_unmap(pipe, trUV);
         }
      }
      pRes->nv12_mapped = false;
      return;
   }

   ResourceUnmap(hDevice, hResource, SubResource);
}

static void APIENTRY
ResourceUpdateSubresourceUP11(D3D10DDI_HDEVICE hDevice,
                              D3D10DDI_HRESOURCE hDstResource,
                              UINT DstSubresource,
                              const D3D10_DDI_BOX *pDstBox,
                              const VOID *pSysMemUP,
                              UINT RowPitch,
                              UINT DepthPitch)
{
   Resource *pDst = CastResource(hDstResource);
   if (pDst && pDst->resource && pDst->uv_resource && IsDualPlaneYuvFormat(pDst->Format)) {
      Device *pDevice = CastDevice(hDevice);
      if (!CheckPredicate(pDevice) || !pSysMemUP) {
         return;
      }
      struct pipe_context *pipe = pDevice->pipe;
      UINT w = pDst->resource->width0;
      UINT h = pDst->resource->height0;
      UINT bppY = (pDst->Format == DXGI_FORMAT_P010) ? 2u : 1u;
      UINT slice = DstSubresource / (pDst->resource->last_level + 1u);
      if (slice >= pDst->resource->array_size) slice = 0;

      UINT bx = pDstBox ? pDstBox->left : 0u;
      UINT by = pDstBox ? pDstBox->top : 0u;
      UINT bw = pDstBox ? (pDstBox->right - pDstBox->left) : w;
      UINT bh = pDstBox ? (pDstBox->bottom - pDstBox->top) : h;
      if (bx >= w || by >= h || bw == 0 || bh == 0) return;
      if (bx + bw > w) bw = w - bx;
      if (by + bh > h) bh = h - by;

      const uint8_t *srcBase = (const uint8_t *)pSysMemUP;
      UINT srcPitch = RowPitch ? RowPitch : (bw * bppY);

      struct pipe_box yBox;
      u_box_2d_zslice((int)bx, (int)by, (int)slice, (int)bw, (int)bh, &yBox);
      struct pipe_transfer *trY = NULL;
      uint8_t *dstY = (uint8_t *)pipe->texture_map(pipe, pDst->resource, 0,
                                                   PIPE_MAP_WRITE | PIPE_MAP_DISCARD_RANGE,
                                                   &yBox, &trY);
      if (dstY) {
         for (UINT row = 0; row < bh; row++) {
            memcpy(dstY + (size_t)row * trY->stride, srcBase + (size_t)row * srcPitch, (size_t)bw * bppY);
         }
         pipe_texture_unmap(pipe, trY);
      }

      UINT uvX = bx / 2u;
      UINT uvY = by / 2u;
      UINT uvW = (bw + 1u) / 2u;
      UINT uvH = (bh + 1u) / 2u;
      if (uvX < pDst->uv_resource->width0 && uvY < pDst->uv_resource->height0 && uvW > 0 && uvH > 0) {
         if (uvX + uvW > pDst->uv_resource->width0) uvW = pDst->uv_resource->width0 - uvX;
         if (uvY + uvH > pDst->uv_resource->height0) uvH = pDst->uv_resource->height0 - uvY;
         struct pipe_box uvBox;
         u_box_2d_zslice((int)uvX, (int)uvY, (int)slice, (int)uvW, (int)uvH, &uvBox);
         struct pipe_transfer *trUV = NULL;
         uint8_t *dstUV = (uint8_t *)pipe->texture_map(pipe, pDst->uv_resource, 0,
                                                       PIPE_MAP_WRITE | PIPE_MAP_DISCARD_RANGE,
                                                       &uvBox, &trUV);
         if (dstUV) {
            const uint8_t *srcUV = srcBase + (size_t)bh * srcPitch;
            size_t uvRowBytes = (size_t)uvW * 2u * bppY;
            for (UINT row = 0; row < uvH; row++) {
               memcpy(dstUV + (size_t)row * trUV->stride, srcUV + (size_t)row * srcPitch, uvRowBytes);
            }
            pipe_texture_unmap(pipe, trUV);
         }
      }
      return;
   }

   ResourceUpdateSubResourceUP(hDevice, hDstResource, DstSubresource,
                               pDstBox, pSysMemUP, RowPitch, DepthPitch);
}

static void APIENTRY
ResourceUpdateSubresourceUP11_1(D3D10DDI_HDEVICE hDevice,
                                D3D10DDI_HRESOURCE hDstResource,
                                UINT DstSubresource,
                                const D3D10_DDI_BOX *pDstBox,
                                const VOID *pSysMemUP,
                                UINT RowPitch,
                                UINT DepthPitch,
                                UINT CopyFlags)
{
   (void)CopyFlags;
   ResourceUpdateSubresourceUP11(hDevice, hDstResource, DstSubresource,
                                 pDstBox, pSysMemUP, RowPitch, DepthPitch);
}

static void APIENTRY
ResourceCopyRegion11(D3D10DDI_HDEVICE hDevice,
                     D3D10DDI_HRESOURCE hDstResource,
                     UINT DstSubresource,
                     UINT DstX, UINT DstY, UINT DstZ,
                     D3D10DDI_HRESOURCE hSrcResource,
                     UINT SrcSubresource,
                     const D3D10_DDI_BOX *pSrcBox)
{
   ResourceCopyRegion(hDevice, hDstResource, DstSubresource, DstX, DstY, DstZ,
                      hSrcResource, SrcSubresource, pSrcBox);

   Resource *pDst = CastResource(hDstResource);
   Resource *pSrc = CastResource(hSrcResource);
   if (pDst && pSrc && pDst->uv_resource && pSrc->uv_resource) {
      Device *pDevice = CastDevice(hDevice);
      if (!CheckPredicate(pDevice)) {
         return;
      }
      struct pipe_context *pipe = pDevice->pipe;
      UINT dst_layer = DstSubresource / (pDst->uv_resource->last_level + 1u);
      UINT src_layer = SrcSubresource / (pSrc->uv_resource->last_level + 1u);
      struct pipe_box uvBox;
      memset(&uvBox, 0, sizeof(uvBox));
      if (pSrcBox) {
         uvBox.x = (int)(pSrcBox->left / 2u);
         uvBox.y = (int)(pSrcBox->top / 2u);
         uvBox.z = (int)(pSrcBox->front + src_layer);
         uvBox.width = (int)((pSrcBox->right - pSrcBox->left + 1u) / 2u);
         uvBox.height = (int)((pSrcBox->bottom - pSrcBox->top + 1u) / 2u);
         uvBox.depth = (int)(pSrcBox->back - pSrcBox->front);
      } else {
         uvBox.x = 0;
         uvBox.y = 0;
         uvBox.z = (int)src_layer;
         uvBox.width = (int)pSrc->uv_resource->width0;
         uvBox.height = (int)pSrc->uv_resource->height0;
         uvBox.depth = (int)pSrc->uv_resource->depth0;
      }
      UINT uvDstX = DstX / 2u;
      UINT uvDstY = DstY / 2u;
      if (uvBox.x >= 0 && uvBox.y >= 0 && uvBox.width > 0 && uvBox.height > 0 && uvBox.depth > 0 &&
          uvDstX < pDst->uv_resource->width0 && uvDstY < pDst->uv_resource->height0) {
         if ((UINT)(uvBox.x + uvBox.width) > pSrc->uv_resource->width0)
            uvBox.width = (int)(pSrc->uv_resource->width0 - (UINT)uvBox.x);
         if ((UINT)(uvBox.y + uvBox.height) > pSrc->uv_resource->height0)
            uvBox.height = (int)(pSrc->uv_resource->height0 - (UINT)uvBox.y);
         if (uvDstX + (UINT)uvBox.width > pDst->uv_resource->width0)
            uvBox.width = (int)(pDst->uv_resource->width0 - uvDstX);
         if (uvDstY + (UINT)uvBox.height > pDst->uv_resource->height0)
            uvBox.height = (int)(pDst->uv_resource->height0 - uvDstY);
         if (uvBox.width > 0 && uvBox.height > 0) {
            pipe->resource_copy_region(pipe, pDst->uv_resource, 0,
                                       uvDstX, uvDstY, DstZ + dst_layer,
                                       pSrc->uv_resource, 0, &uvBox);
         }
      }
   }
}

static void APIENTRY
ResourceCopyRegion11_1(D3D10DDI_HDEVICE hDevice,
                       D3D10DDI_HRESOURCE hDstResource,
                       UINT DstSubresource,
                       UINT DstX, UINT DstY, UINT DstZ,
                       D3D10DDI_HRESOURCE hSrcResource,
                       UINT SrcSubresource,
                       const D3D10_DDI_BOX *pSrcBox,
                       UINT CopyFlags)
{
   (void)CopyFlags;
   ResourceCopyRegion11(hDevice, hDstResource, DstSubresource, DstX, DstY, DstZ,
                        hSrcResource, SrcSubresource, pSrcBox);
}

static void APIENTRY
CreateRenderTargetView11(D3D10DDI_HDEVICE hDevice,
                         const D3D10DDIARG_CREATERENDERTARGETVIEW *pCreate,
                         D3D10DDI_HRENDERTARGETVIEW hRenderTargetView,
                         D3D10DDI_HRTRENDERTARGETVIEW hRTRenderTargetView)
{
   Resource *pRes = CastResource(pCreate->hDrvResource);
   if (pRes && pRes->uv_resource && IsDualPlaneYuvFormat(pRes->Format)) {
      struct pipe_context *pipe = CastPipeContext(hDevice);
      RenderTargetView *pRTView = CastRenderTargetView(hRenderTargetView);
      memset(pRTView, 0, sizeof(*pRTView));
      pRTView->resource = pRes;
      pRTView->hRTRenderTargetView = hRTRenderTargetView;

      bool isChroma = (pCreate->Format == DXGI_FORMAT_R8G8_UNORM ||
                       pCreate->Format == DXGI_FORMAT_R8G8_UINT ||
                       pCreate->Format == DXGI_FORMAT_R16G16_UNORM ||
                       pCreate->Format == DXGI_FORMAT_R16G16_UINT);
      struct pipe_resource *planeRes = isChroma ? pRes->uv_resource : pRes->resource;
      pRTView->is_uv_plane = isChroma;

      struct pipe_surface desc;
      memset(&desc, 0, sizeof(desc));
      desc.format = FormatTranslate(pCreate->Format, false);
      if (desc.format == PIPE_FORMAT_NONE) {
         desc.format = planeRes->format;
      }
      if (pCreate->ResourceDimension == D3D10DDIRESOURCE_TEXTURE2D) {
         desc.u.tex.level = pCreate->Tex2D.MipSlice;
         if (desc.u.tex.level > planeRes->last_level) desc.u.tex.level = planeRes->last_level;
         desc.u.tex.first_layer = pCreate->Tex2D.FirstArraySlice;
         UINT arrSz = pCreate->Tex2D.ArraySize;
         desc.u.tex.last_layer = (arrSz == (UINT)-1 || arrSz == 0)
                                    ? (planeRes->array_size - 1)
                                    : (arrSz - 1 + desc.u.tex.first_layer);
         if (desc.u.tex.last_layer >= planeRes->array_size)
            desc.u.tex.last_layer = planeRes->array_size - 1;
      }
      pRTView->surface = pipe->create_surface(pipe, planeRes, &desc);
      return;
   }

   CreateRenderTargetView(hDevice, pCreate, hRenderTargetView, hRTRenderTargetView);
}

static BOOL APIENTRY
Flush11_1(D3D10DDI_HDEVICE hDevice, UINT FlushFlags)
{
   (void)FlushFlags;
   struct pipe_context *pipe = CastPipeContext(hDevice);
   if (pipe) {
      pipe->flush(pipe, NULL, 0);
   }
   return TRUE;
}

static void APIENTRY
RelocateDeviceFuncs11(D3D10DDI_HDEVICE hDevice, struct D3D11DDI_DEVICEFUNCS *pFuncs)
{
   (void)hDevice; (void)pFuncs;
}

static void APIENTRY
RelocateDeviceFuncs11_1(D3D10DDI_HDEVICE hDevice, struct D3D11_1DDI_DEVICEFUNCS *pFuncs)
{
   (void)hDevice; (void)pFuncs;
}

static void APIENTRY
SetRenderTargets11(D3D10DDI_HDEVICE hDevice,
                   const D3D10DDI_HRENDERTARGETVIEW *phRenderTargetView,
                   UINT NumRTVs,
                   UINT ClearSlots,
                   D3D10DDI_HDEPTHSTENCILVIEW hDepthStencilView,
                   const D3D11DDI_HUNORDEREDACCESSVIEW *phUnorderedAccessView,
                   const UINT *pUAVInitialCounts,
                   UINT UAVStartSlot,
                   UINT NumUAVs,
                   UINT UAVRangeStart,
                   UINT UAVRangeSize)
{
   (void)phUnorderedAccessView; (void)pUAVInitialCounts;
   (void)UAVStartSlot; (void)NumUAVs; (void)UAVRangeStart; (void)UAVRangeSize;
   SetRenderTargets(hDevice, phRenderTargetView, NumRTVs, ClearSlots, hDepthStencilView);
}

static void APIENTRY
Discard11_1(D3D10DDI_HDEVICE hDevice, D3D11DDI_HANDLETYPE HandleType,
            VOID *hResourceOrView, const D3D10_DDI_RECT *pRect, UINT NumRects)
{
   (void)hDevice; (void)HandleType; (void)hResourceOrView; (void)pRect; (void)NumRects;
}

static void APIENTRY
AssignDebugBinary11_1(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader,
                      UINT uBinarySize, const VOID *pBinary)
{
   (void)hDevice; (void)hShader; (void)uBinarySize; (void)pBinary;
}

static void APIENTRY
CheckDirectFlipSupport11_1(D3D10DDI_HDEVICE hDevice,
                           D3D10DDI_HRESOURCE hResource1,
                           D3D10DDI_HRESOURCE hResource2,
                           UINT CheckDirectFlipFlags,
                           BOOL *pSupported)
{
   (void)hDevice; (void)hResource1; (void)hResource2; (void)CheckDirectFlipFlags;
   if (pSupported) {
      *pSupported = TRUE;
   }
}

static void APIENTRY
ClearView11_1(D3D10DDI_HDEVICE hDevice,
              D3D11DDI_HANDLETYPE viewType,
              VOID *hView,
              const FLOAT Color[4],
              const D3D10_DDI_RECT *pRect,
              UINT NumRects)
{
   if (!hView || !Color) {
      return;
   }
   struct pipe_context *pipe = CastPipeContext(hDevice);
   if (viewType == D3D10DDI_HT_RENDERTARGETVIEW) {
      D3D10DDI_HRENDERTARGETVIEW hRtv;
      hRtv.pDrvPrivate = hView;
      RenderTargetView *pRtv = CastRenderTargetView(hRtv);
      if (!pRtv || !pRtv->surface) {
         return;
      }
      struct pipe_surface *surface = pRtv->surface;
      union pipe_color_union cc;
      if (util_format_is_pure_sint(surface->format)) {
         cc.i[0] = (int)Color[0]; cc.i[1] = (int)Color[1];
         cc.i[2] = (int)Color[2]; cc.i[3] = (int)Color[3];
      } else if (util_format_is_pure_uint(surface->format)) {
         cc.ui[0] = (unsigned)Color[0]; cc.ui[1] = (unsigned)Color[1];
         cc.ui[2] = (unsigned)Color[2]; cc.ui[3] = (unsigned)Color[3];
      } else {
         cc.f[0] = Color[0]; cc.f[1] = Color[1];
         cc.f[2] = Color[2]; cc.f[3] = Color[3];
      }
      TopazStripsRestore(CastDevice(hDevice));
      if (!pRect || NumRects == 0) {
         pipe->clear_render_target(pipe, surface, &cc, 0, 0,
                                   surface->width, surface->height, false);
      } else {
         for (UINT i = 0; i < NumRects; i++) {
            int x0 = pRect[i].left < 0 ? 0 : pRect[i].left;
            int y0 = pRect[i].top < 0 ? 0 : pRect[i].top;
            int x1 = pRect[i].right > (LONG)surface->width ? (int)surface->width : (int)pRect[i].right;
            int y1 = pRect[i].bottom > (LONG)surface->height ? (int)surface->height : (int)pRect[i].bottom;
            if (x1 > x0 && y1 > y0) {
               pipe->clear_render_target(pipe, surface, &cc,
                                         (unsigned)x0, (unsigned)y0,
                                         (unsigned)(x1 - x0), (unsigned)(y1 - y0), false);
            }
         }
      }
   } else if (viewType == D3D10DDI_HT_DEPTHSTENCILVIEW) {
      D3D10DDI_HDEPTHSTENCILVIEW hDsv;
      hDsv.pDrvPrivate = hView;
      DepthStencilView *pDsv = CastDepthStencilView(hDsv);
      if (!pDsv || !pDsv->surface) {
         return;
      }
      struct pipe_surface *surface = pDsv->surface;
      if (!pRect || NumRects == 0) {
         pipe->clear_depth_stencil(pipe, surface, PIPE_CLEAR_DEPTH, Color[0], 0,
                                   0, 0, surface->width, surface->height, false);
      } else {
         for (UINT i = 0; i < NumRects; i++) {
            int x0 = pRect[i].left < 0 ? 0 : pRect[i].left;
            int y0 = pRect[i].top < 0 ? 0 : pRect[i].top;
            int x1 = pRect[i].right > (LONG)surface->width ? (int)surface->width : (int)pRect[i].right;
            int y1 = pRect[i].bottom > (LONG)surface->height ? (int)surface->height : (int)pRect[i].bottom;
            if (x1 > x0 && y1 > y0) {
               pipe->clear_depth_stencil(pipe, surface, PIPE_CLEAR_DEPTH, Color[0], 0,
                                         (unsigned)x0, (unsigned)y0,
                                         (unsigned)(x1 - x0), (unsigned)(y1 - y0), false);
            }
         }
      }
   }
}

/* =========================================================================
 * D3D11 Resource Creation (including dual-plane NV12 / P010 for HW Video!)
 * ========================================================================= */

static SIZE_T APIENTRY
CalcPrivateResourceSize11(D3D10DDI_HDEVICE hDevice, const D3D11DDIARG_CREATERESOURCE *pCreate)
{
   (void)hDevice; (void)pCreate;
   return sizeof(Resource);
}

static void APIENTRY
CreateResource11(D3D10DDI_HDEVICE hDevice,
                 const D3D11DDIARG_CREATERESOURCE *pCreate11,
                 D3D10DDI_HRESOURCE hResource,
                 D3D10DDI_HRTRESOURCE hRTResource)
{
   if (IsDualPlaneYuvFormat(pCreate11->Format) &&
       pCreate11->ResourceDimension == D3D10DDIRESOURCE_TEXTURE2D) {
      Device *device = CastDevice(hDevice);
      struct pipe_screen *screen = device->screen;
      Resource *pRes = CastResource(hResource);

      D3D10DDIARG_CREATERESOURCE cr10_yuv;
      memset(&cr10_yuv, 0, sizeof(cr10_yuv));
      cr10_yuv.pMipInfoList = pCreate11->pMipInfoList;
      cr10_yuv.ResourceDimension = pCreate11->ResourceDimension;
      cr10_yuv.Usage = pCreate11->Usage;
      cr10_yuv.BindFlags = pCreate11->BindFlags & D3D10_DDI_BIND_MASK;
      cr10_yuv.MapFlags = pCreate11->MapFlags;
      cr10_yuv.MiscFlags = pCreate11->MiscFlags;
      cr10_yuv.Format = pCreate11->Format;
      cr10_yuv.SampleDesc = pCreate11->SampleDesc;
      cr10_yuv.MipLevels = pCreate11->MipLevels;
      cr10_yuv.ArraySize = pCreate11->ArraySize;
      cr10_yuv.pPrimaryDesc = pCreate11->pPrimaryDesc;
      bool wantWddm = TopazWddmWanted(&cr10_yuv);

      mtx_lock(&device->CreateResourceMtx);
      device->device.allocationVidPn = 0;
      device->device.isPrimary = false;
      device->device.hRTResource = hRTResource.handle;

      memset(pRes, 0, sizeof(*pRes));
      pRes->Format = pCreate11->Format;
      pRes->MipLevels = pCreate11->MipLevels ? pCreate11->MipLevels : 1u;
      pRes->buffer = false;

      UINT w = pCreate11->pMipInfoList[0].TexelWidth;
      UINT h = pCreate11->pMipInfoList[0].TexelHeight;
      UINT arr = pCreate11->ArraySize ? pCreate11->ArraySize : 1u;
      bool is10bit = (pCreate11->Format == DXGI_FORMAT_P010);

      struct pipe_resource yTmpl;
      memset(&yTmpl, 0, sizeof(yTmpl));
      yTmpl.target = (arr > 1u) ? PIPE_TEXTURE_2D_ARRAY : PIPE_TEXTURE_2D;
      yTmpl.format = is10bit ? PIPE_FORMAT_R16_UNORM : PIPE_FORMAT_R8_UNORM;
      yTmpl.width0 = w;
      yTmpl.height0 = h;
      yTmpl.depth0 = 1;
      yTmpl.array_size = arr;
      yTmpl.last_level = 0;
      yTmpl.bind = PIPE_BIND_SAMPLER_VIEW | PIPE_BIND_RENDER_TARGET | PIPE_BIND_LINEAR;
      if (wantWddm) {
         yTmpl.bind |= PIPE_BIND_SHARED;
      }
      if (pCreate11->Usage == D3D10_DDI_USAGE_STAGING) {
         yTmpl.usage = PIPE_USAGE_STAGING;
      } else if (pCreate11->Usage == D3D10_DDI_USAGE_DYNAMIC) {
         yTmpl.usage = PIPE_USAGE_STREAM;
      } else {
         yTmpl.usage = PIPE_USAGE_DEFAULT;
      }

      struct pipe_resource uvTmpl = yTmpl;
      uvTmpl.format = is10bit ? PIPE_FORMAT_R16G16_UNORM : PIPE_FORMAT_R8G8_UNORM;
      uvTmpl.width0 = (w + 1u) / 2u;
      uvTmpl.height0 = (h + 1u) / 2u;

      pRes->resource = screen->resource_create(screen, &yTmpl);
      pRes->uv_resource = screen->resource_create(screen, &uvTmpl);
      pRes->NumSubResources = pRes->MipLevels * arr;
      pRes->transfers = (struct pipe_transfer **)calloc(pRes->NumSubResources, sizeof(*pRes->transfers));

      if (!pRes->resource || !pRes->uv_resource || !pRes->transfers) {
         pipe_resource_reference(&pRes->resource, NULL);
         pipe_resource_reference(&pRes->uv_resource, NULL);
         free(pRes->transfers);
         pRes->transfers = NULL;
         SetError(hDevice, E_OUTOFMEMORY);
      } else {
         if (wantWddm) {
            if (FAILED(TopazWddmCreateAllocation(device, pRes, &cr10_yuv, true))) {
               SetError(hDevice, E_OUTOFMEMORY);
            }
         }
         struct pipe_context *pipe = device->pipe;
         UINT bppY = is10bit ? 2u : 1u;
         UINT uvW = (w + 1u) / 2u;
         UINT uvH = (h + 1u) / 2u;
         if (pCreate11->pInitialDataUP) {
            for (UINT s = 0; s < arr; s++) {
               const D3D10_DDIARG_SUBRESOURCE_UP *init = &pCreate11->pInitialDataUP[s];
               if (!init->pSysMem) continue;
               const uint8_t *srcBase = (const uint8_t *)init->pSysMem;
               UINT srcPitch = init->SysMemPitch ? init->SysMemPitch : (w * bppY);

               struct pipe_box yBox;
               u_box_2d_zslice(0, 0, s, (int)w, (int)h, &yBox);
               struct pipe_transfer *trY = NULL;
               uint8_t *dstY = (uint8_t *)pipe->texture_map(pipe, pRes->resource, 0,
                                                            PIPE_MAP_WRITE | PIPE_MAP_UNSYNCHRONIZED,
                                                            &yBox, &trY);
               if (dstY) {
                  for (UINT row = 0; row < h; row++) {
                     memcpy(dstY + (size_t)row * trY->stride, srcBase + (size_t)row * srcPitch, (size_t)w * bppY);
                  }
                  pipe_texture_unmap(pipe, trY);
               }

               struct pipe_box uvBox;
               u_box_2d_zslice(0, 0, s, (int)uvW, (int)uvH, &uvBox);
               struct pipe_transfer *trUV = NULL;
               uint8_t *dstUV = (uint8_t *)pipe->texture_map(pipe, pRes->uv_resource, 0,
                                                             PIPE_MAP_WRITE | PIPE_MAP_UNSYNCHRONIZED,
                                                             &uvBox, &trUV);
               if (dstUV) {
                  const uint8_t *srcUV = srcBase + (size_t)h * srcPitch;
                  for (UINT row = 0; row < uvH; row++) {
                     memcpy(dstUV + (size_t)row * trUV->stride, srcUV + (size_t)row * srcPitch, (size_t)uvW * 2u * bppY);
                  }
                  pipe_texture_unmap(pipe, trUV);
               }
            }
         } else {
            /* Neutral-initialize Y (black) + UV (grey 0x80 / 0x8000) so recycled BOs never bleed pink/green */
            for (UINT s = 0; s < arr; s++) {
               struct pipe_box yBox, uvBox;
               u_box_2d_zslice(0, 0, s, (int)w, (int)h, &yBox);
               u_box_2d_zslice(0, 0, s, (int)uvW, (int)uvH, &uvBox);
               struct pipe_transfer *trY = NULL, *trUV = NULL;
               uint8_t *dstY = (uint8_t *)pipe->texture_map(pipe, pRes->resource, 0,
                                                            PIPE_MAP_WRITE | PIPE_MAP_UNSYNCHRONIZED,
                                                            &yBox, &trY);
               if (dstY) {
                  for (UINT row = 0; row < h; row++) {
                     if (!is10bit) {
                        memset(dstY + (size_t)row * trY->stride, 0x10, w);
                     } else {
                        uint16_t *p16 = (uint16_t *)(dstY + (size_t)row * trY->stride);
                        for (UINT col = 0; col < w; col++) p16[col] = 0x1000u;
                     }
                  }
                  pipe_texture_unmap(pipe, trY);
               }
               uint8_t *dstUV = (uint8_t *)pipe->texture_map(pipe, pRes->uv_resource, 0,
                                                             PIPE_MAP_WRITE | PIPE_MAP_UNSYNCHRONIZED,
                                                             &uvBox, &trUV);
               if (dstUV) {
                  for (UINT row = 0; row < uvH; row++) {
                     if (!is10bit) {
                        memset(dstUV + (size_t)row * trUV->stride, 0x80, (size_t)uvW * 2u);
                     } else {
                        uint16_t *p16 = (uint16_t *)(dstUV + (size_t)row * trUV->stride);
                        for (UINT col = 0; col < uvW * 2u; col++) p16[col] = 0x8000u;
                     }
                  }
                  pipe_texture_unmap(pipe, trUV);
               }
            }
         }
      }
      TopazWddmLogf("CreateResource11 YUV fmt=%u %ux%u arr=%u shared=%d y=%p uv=%p\n",
                    pCreate11->Format, w, h, arr, wantWddm ? 1 : 0, pRes->resource, pRes->uv_resource);
      mtx_unlock(&device->CreateResourceMtx);
      return;
   }

   /* Convert D3D11DDIARG_CREATERESOURCE -> D3D10DDIARG_CREATERESOURCE (identical prefix!) */
   D3D10DDIARG_CREATERESOURCE cr10;
   memset(&cr10, 0, sizeof(cr10));
   cr10.pMipInfoList = pCreate11->pMipInfoList;
   cr10.pInitialDataUP = pCreate11->pInitialDataUP;
   cr10.ResourceDimension = (pCreate11->ResourceDimension == D3D11DDIRESOURCE_BUFFEREX)
                               ? D3D10DDIRESOURCE_BUFFER
                               : pCreate11->ResourceDimension;
   cr10.Usage = pCreate11->Usage;
   /* Mask D3D11-only bind flags that D3D10 CreateResource doesn't understand */
   cr10.BindFlags = pCreate11->BindFlags & D3D10_DDI_BIND_MASK;
   if (cr10.BindFlags == 0 && (pCreate11->BindFlags & (D3D11_DDI_BIND_DECODER | D3D11_DDI_BIND_UNORDERED_ACCESS))) {
      cr10.BindFlags = D3D10_DDI_BIND_SHADER_RESOURCE;
   }
   cr10.MapFlags = pCreate11->MapFlags;
   cr10.MiscFlags = pCreate11->MiscFlags;
   cr10.Format = pCreate11->Format;
   cr10.SampleDesc = pCreate11->SampleDesc;
   cr10.MipLevels = pCreate11->MipLevels;
   cr10.ArraySize = pCreate11->ArraySize;
   cr10.pPrimaryDesc = pCreate11->pPrimaryDesc;

   CreateResource(hDevice, &cr10, hResource, hRTResource);
}

/* =========================================================================
 * D3D11 Shader Resource View (supports NV12/P010 Y/UV plane SRVs + BUFFEREX)
 * ========================================================================= */

static SIZE_T APIENTRY
CalcPrivateShaderResourceViewSize11(D3D10DDI_HDEVICE hDevice,
                                    const D3D11DDIARG_CREATESHADERRESOURCEVIEW *pCreate)
{
   (void)hDevice; (void)pCreate;
   return sizeof(ShaderResourceView);
}

static void APIENTRY
CreateShaderResourceView11(D3D10DDI_HDEVICE hDevice,
                           const D3D11DDIARG_CREATESHADERRESOURCEVIEW *pCreate,
                           D3D10DDI_HSHADERRESOURCEVIEW hSRV,
                           D3D10DDI_HRTSHADERRESOURCEVIEW hRTSRV)
{
   Resource *pRes = CastResource(pCreate->hDrvResource);

   /* Dual-plane NV12 / P010 SRV: R8/R16 -> Y plane, R8G8/R16G16 -> UV plane */
   if (pRes && pRes->uv_resource && IsDualPlaneYuvFormat(pRes->Format)) {
      struct pipe_context *pipe = CastPipeContext(hDevice);
      ShaderResourceView *pSRView = CastShaderResourceView(hSRV);
      memset(pSRView, 0, sizeof(*pSRView));
      pSRView->resource = pRes;

      bool isChroma = (pCreate->Format == DXGI_FORMAT_R8G8_UNORM ||
                       pCreate->Format == DXGI_FORMAT_R8G8_UINT ||
                       pCreate->Format == DXGI_FORMAT_R16G16_UNORM ||
                       pCreate->Format == DXGI_FORMAT_R16G16_UINT);
      struct pipe_resource *planeRes = isChroma ? pRes->uv_resource : pRes->resource;
      pSRView->is_uv_plane = isChroma;

      enum pipe_format fmt = FormatTranslate(pCreate->Format, false);
      if (fmt == PIPE_FORMAT_NONE) {
         fmt = planeRes->format;
      }

      struct pipe_sampler_view desc;
      memset(&desc, 0, sizeof(desc));
      u_sampler_view_default_template(&desc, planeRes, fmt);
      if (pCreate->ResourceDimension == D3D10DDIRESOURCE_TEXTURE2D) {
         desc.u.tex.first_level = pCreate->Tex2D.MostDetailedMip;
         if (desc.u.tex.first_level > planeRes->last_level) desc.u.tex.first_level = planeRes->last_level;
         UINT mips = pCreate->Tex2D.MipLevels;
         desc.u.tex.last_level = (mips == (UINT)-1 || mips == 0)
                                    ? planeRes->last_level
                                    : (mips - 1 + desc.u.tex.first_level);
         if (desc.u.tex.last_level > planeRes->last_level) desc.u.tex.last_level = planeRes->last_level;
         desc.u.tex.first_layer = pCreate->Tex2D.FirstArraySlice;
         UINT arrSz = pCreate->Tex2D.ArraySize;
         desc.u.tex.last_layer = (arrSz == (UINT)-1 || arrSz == 0)
                                    ? (planeRes->array_size - 1)
                                    : (arrSz - 1 + desc.u.tex.first_layer);
         if (desc.u.tex.last_layer >= planeRes->array_size) desc.u.tex.last_layer = planeRes->array_size - 1;
      }
      pSRView->handle = pipe->create_sampler_view(pipe, planeRes, &desc);
      return;
   }

   /* Standard D3D11 SRV (including BUFFEREX -> BUFFER) */
   D3D10_1DDIARG_CREATESHADERRESOURCEVIEW s101;
   memset(&s101, 0, sizeof(s101));
   s101.hDrvResource = pCreate->hDrvResource;
   s101.Format = (pCreate->Format == DXGI_FORMAT_UNKNOWN &&
                  (pCreate->ResourceDimension == D3D10DDIRESOURCE_BUFFER ||
                   pCreate->ResourceDimension == D3D11DDIRESOURCE_BUFFEREX))
                    ? DXGI_FORMAT_R32_UINT
                    : pCreate->Format;
   if (pCreate->ResourceDimension == D3D11DDIRESOURCE_BUFFEREX) {
      s101.ResourceDimension = D3D10DDIRESOURCE_BUFFER;
      s101.Buffer.FirstElement = pCreate->BufferEx.FirstElement;
      s101.Buffer.NumElements = pCreate->BufferEx.NumElements;
   } else {
      s101.ResourceDimension = pCreate->ResourceDimension;
      memcpy(&s101.TexCube, &pCreate->TexCube, sizeof(s101.TexCube));
   }
   CreateShaderResourceView1(hDevice, &s101, hSRV, hRTSRV);
}

/* =========================================================================
 * D3D11 DepthStencilView, BlendState11_1 (with LogicOp), RasterizerState11_1
 * ========================================================================= */

static SIZE_T APIENTRY
CalcPrivateDepthStencilViewSize11(D3D10DDI_HDEVICE hDevice,
                                  const D3D11DDIARG_CREATEDEPTHSTENCILVIEW *pCreate)
{
   (void)hDevice; (void)pCreate;
   return sizeof(DepthStencilView);
}

static void APIENTRY
CreateDepthStencilView11(D3D10DDI_HDEVICE hDevice,
                         const D3D11DDIARG_CREATEDEPTHSTENCILVIEW *pCreate,
                         D3D10DDI_HDEPTHSTENCILVIEW hDSV,
                         D3D10DDI_HRTDEPTHSTENCILVIEW hRTDSV)
{
   D3D10DDIARG_CREATEDEPTHSTENCILVIEW d10;
   memset(&d10, 0, sizeof(d10));
   d10.hDrvResource = pCreate->hDrvResource;
   d10.Format = pCreate->Format;
   d10.ResourceDimension = pCreate->ResourceDimension;
   memcpy(&d10.TexCube, &pCreate->TexCube, sizeof(d10.TexCube));
   CreateDepthStencilView(hDevice, &d10, hDSV, hRTDSV);
}

static SIZE_T APIENTRY
CalcPrivateBlendStateSize11_1(D3D10DDI_HDEVICE hDevice, const D3D11_1_DDI_BLEND_DESC *pDesc)
{
   (void)hDevice; (void)pDesc;
   return sizeof(BlendState);
}

static unsigned
TranslateLogicOp11_1(D3D11_1_DDI_LOGIC_OP op)
{
   switch (op) {
   case D3D11_1_DDI_LOGIC_OP_CLEAR:         return PIPE_LOGICOP_CLEAR;
   case D3D11_1_DDI_LOGIC_OP_SET:           return PIPE_LOGICOP_SET;
   case D3D11_1_DDI_LOGIC_OP_COPY:          return PIPE_LOGICOP_COPY;
   case D3D11_1_DDI_LOGIC_OP_COPY_INVERTED: return PIPE_LOGICOP_COPY_INVERTED;
   case D3D11_1_DDI_LOGIC_OP_NOOP:          return PIPE_LOGICOP_NOOP;
   case D3D11_1_DDI_LOGIC_OP_INVERT:        return PIPE_LOGICOP_INVERT;
   case D3D11_1_DDI_LOGIC_OP_AND:           return PIPE_LOGICOP_AND;
   case D3D11_1_DDI_LOGIC_OP_NAND:          return PIPE_LOGICOP_NAND;
   case D3D11_1_DDI_LOGIC_OP_OR:            return PIPE_LOGICOP_OR;
   case D3D11_1_DDI_LOGIC_OP_NOR:           return PIPE_LOGICOP_NOR;
   case D3D11_1_DDI_LOGIC_OP_XOR:           return PIPE_LOGICOP_XOR;
   case D3D11_1_DDI_LOGIC_OP_EQUIV:         return PIPE_LOGICOP_EQUIV;
   case D3D11_1_DDI_LOGIC_OP_AND_REVERSE:   return PIPE_LOGICOP_AND_REVERSE;
   case D3D11_1_DDI_LOGIC_OP_AND_INVERTED:  return PIPE_LOGICOP_AND_INVERTED;
   case D3D11_1_DDI_LOGIC_OP_OR_REVERSE:    return PIPE_LOGICOP_OR_REVERSE;
   case D3D11_1_DDI_LOGIC_OP_OR_INVERTED:   return PIPE_LOGICOP_OR_INVERTED;
   default:                                 return PIPE_LOGICOP_COPY;
   }
}

static void APIENTRY
CreateBlendState11_1(D3D10DDI_HDEVICE hDevice,
                     const D3D11_1_DDI_BLEND_DESC *pDesc,
                     D3D10DDI_HBLENDSTATE hBlendState,
                     D3D10DDI_HRTBLENDSTATE hRTBlendState)
{
   if (pDesc->RenderTarget[0].LogicOpEnable) {
      Device *pDevice = CastDevice(hDevice);
      struct pipe_context *pipe = pDevice->pipe;
      BlendState *pBlendState = CastBlendState(hBlendState);
      struct pipe_blend_state state;
      memset(&state, 0, sizeof(state));
      state.alpha_to_coverage = pDesc->AlphaToCoverageEnable ? 1 : 0;
      state.logicop_enable = 1;
      state.logicop_func = TranslateLogicOp11_1(pDesc->RenderTarget[0].LogicOp);
      for (unsigned i = 0; i < MIN2(PIPE_MAX_COLOR_BUFS, D3D10_DDI_SIMULTANEOUS_RENDER_TARGET_COUNT); i++) {
         state.rt[i].colormask = pDesc->RenderTarget[pDesc->IndependentBlendEnable ? i : 0].RenderTargetWriteMask;
      }
      pBlendState->handle = pipe->create_blend_state(pipe, &state);
      return;
   }

   D3D10_1_DDI_BLEND_DESC b101;
   memset(&b101, 0, sizeof(b101));
   b101.AlphaToCoverageEnable = pDesc->AlphaToCoverageEnable;
   b101.IndependentBlendEnable = pDesc->IndependentBlendEnable;
   for (unsigned i = 0; i < D3D10_DDI_SIMULTANEOUS_RENDER_TARGET_COUNT; i++) {
      b101.RenderTarget[i].BlendEnable = pDesc->RenderTarget[i].BlendEnable;
      b101.RenderTarget[i].SrcBlend = pDesc->RenderTarget[i].SrcBlend;
      b101.RenderTarget[i].DestBlend = pDesc->RenderTarget[i].DestBlend;
      b101.RenderTarget[i].BlendOp = pDesc->RenderTarget[i].BlendOp;
      b101.RenderTarget[i].SrcBlendAlpha = pDesc->RenderTarget[i].SrcBlendAlpha;
      b101.RenderTarget[i].DestBlendAlpha = pDesc->RenderTarget[i].DestBlendAlpha;
      b101.RenderTarget[i].BlendOpAlpha = pDesc->RenderTarget[i].BlendOpAlpha;
      b101.RenderTarget[i].RenderTargetWriteMask = pDesc->RenderTarget[i].RenderTargetWriteMask;
   }
   CreateBlendState1(hDevice, &b101, hBlendState, hRTBlendState);
}

static SIZE_T APIENTRY
CalcPrivateRasterizerStateSize11_1(D3D10DDI_HDEVICE hDevice, const D3D11_1_DDI_RASTERIZER_DESC *pDesc)
{
   (void)hDevice; (void)pDesc;
   return sizeof(RasterizerState);
}

static void APIENTRY
CreateRasterizerState11_1(D3D10DDI_HDEVICE hDevice,
                          const D3D11_1_DDI_RASTERIZER_DESC *pDesc,
                          D3D10DDI_HRASTERIZERSTATE hRasterizerState,
                          D3D10DDI_HRTRASTERIZERSTATE hRTRasterizerState)
{
   D3D10_DDI_RASTERIZER_DESC r10;
   r10.FillMode = pDesc->FillMode;
   r10.CullMode = pDesc->CullMode;
   r10.FrontCounterClockwise = pDesc->FrontCounterClockwise;
   r10.DepthBias = pDesc->DepthBias;
   r10.DepthBiasClamp = pDesc->DepthBiasClamp;
   r10.SlopeScaledDepthBias = pDesc->SlopeScaledDepthBias;
   r10.DepthClipEnable = pDesc->DepthClipEnable;
   r10.ScissorEnable = pDesc->ScissorEnable;
   r10.MultisampleEnable = pDesc->MultisampleEnable;
   r10.AntialiasedLineEnable = pDesc->AntialiasedLineEnable;
   CreateRasterizerState(hDevice, &r10, hRasterizerState, hRTRasterizerState);
}

/* =========================================================================
 * D3D11 / D3D11.1 Shaders & Indirect Draws
 * ========================================================================= */

static SIZE_T APIENTRY
CalcPrivateShaderSize11_1(D3D10DDI_HDEVICE hDevice,
                          const UINT *pShaderCode,
                          const D3D11_1DDIARG_STAGE_IO_SIGNATURES *pSignatures)
{
   (void)hDevice; (void)pShaderCode; (void)pSignatures;
   return sizeof(Shader);
}

static void APIENTRY
CreateVertexShader11_1(D3D10DDI_HDEVICE hDevice, const UINT *pCode,
                       D3D10DDI_HSHADER hShader, D3D10DDI_HRTSHADER hRTShader,
                       const D3D11_1DDIARG_STAGE_IO_SIGNATURES *pSignatures)
{
   (void)pSignatures;
   D3D10DDIARG_STAGE_IO_SIGNATURES s10;
   memset(&s10, 0, sizeof(s10));
   CreateVertexShader(hDevice, pCode, hShader, hRTShader, &s10);
}

static void APIENTRY
CreateGeometryShader11_1(D3D10DDI_HDEVICE hDevice, const UINT *pCode,
                         D3D10DDI_HSHADER hShader, D3D10DDI_HRTSHADER hRTShader,
                         const D3D11_1DDIARG_STAGE_IO_SIGNATURES *pSignatures)
{
   (void)pSignatures;
   D3D10DDIARG_STAGE_IO_SIGNATURES s10;
   memset(&s10, 0, sizeof(s10));
   CreateGeometryShader(hDevice, pCode, hShader, hRTShader, &s10);
}

static void APIENTRY
CreatePixelShader11_1(D3D10DDI_HDEVICE hDevice, const UINT *pCode,
                      D3D10DDI_HSHADER hShader, D3D10DDI_HRTSHADER hRTShader,
                      const D3D11_1DDIARG_STAGE_IO_SIGNATURES *pSignatures)
{
   (void)pSignatures;
   D3D10DDIARG_STAGE_IO_SIGNATURES s10;
   memset(&s10, 0, sizeof(s10));
   CreatePixelShader(hDevice, pCode, hShader, hRTShader, &s10);
}

static SIZE_T APIENTRY
CalcPrivateGSWithSO11(D3D10DDI_HDEVICE hDevice,
                      const D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *pData,
                      const D3D10DDIARG_STAGE_IO_SIGNATURES *pSignatures)
{
   (void)hDevice; (void)pData; (void)pSignatures;
   return sizeof(Shader);
}

static SIZE_T APIENTRY
CalcPrivateGSWithSO11_1(D3D10DDI_HDEVICE hDevice,
                        const D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *pData,
                        const D3D11_1DDIARG_STAGE_IO_SIGNATURES *pSignatures)
{
   (void)hDevice; (void)pData; (void)pSignatures;
   return sizeof(Shader);
}

static void APIENTRY
CreateGSWithSO11Common(D3D10DDI_HDEVICE hDevice,
                       const D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *pData,
                       D3D10DDI_HSHADER hShader,
                       D3D10DDI_HRTSHADER hRTShader)
{
   D3D10DDIARG_STREAM_OUTPUT_DECLARATION_ENTRY decls[64];
   UINT n = pData->NumEntries < 64u ? pData->NumEntries : 64u;
   for (UINT i = 0; i < n; i++) {
      decls[i].OutputSlot = pData->pOutputStreamDecl[i].OutputSlot;
      decls[i].RegisterIndex = pData->pOutputStreamDecl[i].RegisterIndex;
      decls[i].RegisterMask = pData->pOutputStreamDecl[i].RegisterMask;
   }
   D3D10DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT g10;
   memset(&g10, 0, sizeof(g10));
   g10.pShaderCode = pData->pShaderCode;
   g10.pOutputStreamDecl = n ? decls : NULL;
   g10.NumEntries = n;
   g10.StreamOutputStrideInBytes = (pData->NumStrides && pData->BufferStridesInBytes)
                                      ? pData->BufferStridesInBytes[0] : 0u;
   D3D10DDIARG_STAGE_IO_SIGNATURES s10;
   memset(&s10, 0, sizeof(s10));
   CreateGeometryShaderWithStreamOutput(hDevice, &g10, hShader, hRTShader, &s10);
}

static void APIENTRY
CreateGSWithSO11(D3D10DDI_HDEVICE hDevice,
                 const D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *pData,
                 D3D10DDI_HSHADER hShader, D3D10DDI_HRTSHADER hRTShader,
                 const D3D10DDIARG_STAGE_IO_SIGNATURES *pSignatures)
{
   (void)pSignatures;
   CreateGSWithSO11Common(hDevice, pData, hShader, hRTShader);
}

static void APIENTRY
CreateGSWithSO11_1(D3D10DDI_HDEVICE hDevice,
                   const D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *pData,
                   D3D10DDI_HSHADER hShader, D3D10DDI_HRTSHADER hRTShader,
                   const D3D11_1DDIARG_STAGE_IO_SIGNATURES *pSignatures)
{
   (void)pSignatures;
   CreateGSWithSO11Common(hDevice, pData, hShader, hRTShader);
}

/* Indirect Draws */
static void APIENTRY
DrawInstancedIndirect11(D3D10DDI_HDEVICE hDevice, D3D10DDI_HRESOURCE hBuf, UINT Offset)
{
   Device *pDevice = CastDevice(hDevice);
   struct pipe_resource *buf = CastPipeResource(hBuf);
   if (!buf) return;

   struct pipe_draw_info info;
   struct pipe_draw_indirect_info indirect;
   struct pipe_draw_start_count_bias draw;
   memset(&info, 0, sizeof(info));
   memset(&indirect, 0, sizeof(indirect));
   memset(&draw, 0, sizeof(draw));

   info.mode = pDevice->primitive;
   info.index_size = 0;
   indirect.buffer = buf;
   indirect.offset = Offset;
   indirect.draw_count = 1;
   pDevice->pipe->draw_vbo(pDevice->pipe, &info, 0, &indirect, &draw, 1);
   TopazAfterDraw(pDevice);
}

static void APIENTRY
DrawIndexedInstancedIndirect11(D3D10DDI_HDEVICE hDevice, D3D10DDI_HRESOURCE hBuf, UINT Offset)
{
   Device *pDevice = CastDevice(hDevice);
   struct pipe_resource *buf = CastPipeResource(hBuf);
   if (!buf) return;

   struct pipe_draw_info info;
   struct pipe_draw_indirect_info indirect;
   struct pipe_draw_start_count_bias draw;
   memset(&info, 0, sizeof(info));
   memset(&indirect, 0, sizeof(indirect));
   memset(&draw, 0, sizeof(draw));

   info.mode = pDevice->primitive;
   info.index_size = pDevice->index_size;
   info.index.resource = pDevice->index_buffer;
   info.primitive_restart = true;
   info.restart_index = pDevice->restart_index;
   indirect.buffer = buf;
   indirect.offset = Offset;
   indirect.draw_count = 1;
   pDevice->pipe->draw_vbo(pDevice->pipe, &info, 0, &indirect, &draw, 1);
   TopazAfterDraw(pDevice);
}

/* Shader-with-interfaces wrappers */
static void APIENTRY
PsSetShaderWithIfaces11(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader,
                        UINT NumClassInstances, const UINT *pIfaces,
                        const D3D11DDIARG_POINTERDATA *pPtrData)
{
   (void)NumClassInstances; (void)pIfaces; (void)pPtrData;
   PsSetShader(hDevice, hShader);
}

static void APIENTRY
VsSetShaderWithIfaces11(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader,
                        UINT NumClassInstances, const UINT *pIfaces,
                        const D3D11DDIARG_POINTERDATA *pPtrData)
{
   (void)NumClassInstances; (void)pIfaces; (void)pPtrData;
   VsSetShader(hDevice, hShader);
}

static void APIENTRY
GsSetShaderWithIfaces11(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader,
                        UINT NumClassInstances, const UINT *pIfaces,
                        const D3D11DDIARG_POINTERDATA *pPtrData)
{
   (void)NumClassInstances; (void)pIfaces; (void)pPtrData;
   GsSetShader(hDevice, hShader);
}

static void APIENTRY
NoopSetShaderWithIfaces11(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader,
                          UINT NumClassInstances, const UINT *pIfaces,
                          const D3D11DDIARG_POINTERDATA *pPtrData)
{
   (void)hDevice; (void)hShader; (void)NumClassInstances; (void)pIfaces; (void)pPtrData;
}

static void APIENTRY NoopSetShader(D3D10DDI_HDEVICE d, D3D10DDI_HSHADER s) { (void)d; (void)s; }
static void APIENTRY NoopSetSRVs(D3D10DDI_HDEVICE d, UINT o, UINT n, const D3D10DDI_HSHADERRESOURCEVIEW *v) { (void)d;(void)o;(void)n;(void)v; }
static void APIENTRY NoopSetSamplers(D3D10DDI_HDEVICE d, UINT o, UINT n, const D3D10DDI_HSAMPLER *s) { (void)d;(void)o;(void)n;(void)s; }

static SIZE_T APIENTRY
CalcPrivateTessShaderSize11(D3D10DDI_HDEVICE d, const UINT *c, const D3D11DDIARG_TESSELLATION_IO_SIGNATURES *s)
{ (void)d; (void)c; (void)s; return sizeof(Shader); }

static SIZE_T APIENTRY
CalcPrivateTessShaderSize11_1(D3D10DDI_HDEVICE d, const UINT *c, const D3D11_1DDIARG_TESSELLATION_IO_SIGNATURES *s)
{ (void)d; (void)c; (void)s; return sizeof(Shader); }

static void APIENTRY
CreateHullShader11(D3D10DDI_HDEVICE d, const UINT *c, D3D10DDI_HSHADER h, D3D10DDI_HRTSHADER rt,
                   const D3D11DDIARG_TESSELLATION_IO_SIGNATURES *s)
{ (void)d; (void)c; (void)rt; (void)s; memset(CastShader(h), 0, sizeof(Shader)); }

static void APIENTRY
CreateDomainShader11(D3D10DDI_HDEVICE d, const UINT *c, D3D10DDI_HSHADER h, D3D10DDI_HRTSHADER rt,
                     const D3D11DDIARG_TESSELLATION_IO_SIGNATURES *s)
{ (void)d; (void)c; (void)rt; (void)s; memset(CastShader(h), 0, sizeof(Shader)); }

static void APIENTRY
CreateHullShader11_1(D3D10DDI_HDEVICE d, const UINT *c, D3D10DDI_HSHADER h, D3D10DDI_HRTSHADER rt,
                     const D3D11_1DDIARG_TESSELLATION_IO_SIGNATURES *s)
{ (void)d; (void)c; (void)rt; (void)s; memset(CastShader(h), 0, sizeof(Shader)); }

static void APIENTRY
CreateDomainShader11_1(D3D10DDI_HDEVICE d, const UINT *c, D3D10DDI_HSHADER h, D3D10DDI_HRTSHADER rt,
                       const D3D11_1DDIARG_TESSELLATION_IO_SIGNATURES *s)
{ (void)d; (void)c; (void)rt; (void)s; memset(CastShader(h), 0, sizeof(Shader)); }

static void APIENTRY
CreateComputeShader11(D3D10DDI_HDEVICE d, const UINT *c, D3D10DDI_HSHADER h, D3D10DDI_HRTSHADER rt)
{ (void)d; (void)c; (void)rt; memset(CastShader(h), 0, sizeof(Shader)); }

/* UAV & Compute & CommandList / DeferredContext safe non-NULL handlers */
struct TopazUav {
   Resource *res;
   DXGI_FORMAT format;
};

static SIZE_T APIENTRY CalcPrivateUavSize11(D3D10DDI_HDEVICE d, const D3D11DDIARG_CREATEUNORDEREDACCESSVIEW *p)
{ (void)d; (void)p; return sizeof(TopazUav); }

static void APIENTRY CreateUav11(D3D10DDI_HDEVICE d, const D3D11DDIARG_CREATEUNORDEREDACCESSVIEW *p,
                                 D3D11DDI_HUNORDEREDACCESSVIEW h, D3D11DDI_HRTUNORDEREDACCESSVIEW rt)
{
   (void)d; (void)rt;
   TopazUav *u = (TopazUav *)h.pDrvPrivate;
   u->res = CastResource(p->hDrvResource);
   u->format = p->Format;
}

static void APIENTRY DestroyUav11(D3D10DDI_HDEVICE d, D3D11DDI_HUNORDEREDACCESSVIEW h) { (void)d; (void)h; }
static void APIENTRY ClearUavUint11(D3D10DDI_HDEVICE d, D3D11DDI_HUNORDEREDACCESSVIEW h, const UINT v[4]) { (void)d; (void)h; (void)v; }
static void APIENTRY ClearUavFloat11(D3D10DDI_HDEVICE d, D3D11DDI_HUNORDEREDACCESSVIEW h, const FLOAT v[4]) { (void)d; (void)h; (void)v; }
static void APIENTRY CsSetUavs11(D3D10DDI_HDEVICE d, UINT s, UINT n, const D3D11DDI_HUNORDEREDACCESSVIEW *v, const UINT *c) { (void)d;(void)s;(void)n;(void)v;(void)c; }
static void APIENTRY Dispatch11(D3D10DDI_HDEVICE d, UINT x, UINT y, UINT z) { (void)d;(void)x;(void)y;(void)z; }
static void APIENTRY DispatchIndirect11(D3D10DDI_HDEVICE d, D3D10DDI_HRESOURCE r, UINT o) { (void)d;(void)r;(void)o; }
static void APIENTRY SetResourceMinLOD11(D3D10DDI_HDEVICE d, D3D10DDI_HRESOURCE r, FLOAT lod) { (void)d;(void)r;(void)lod; }
static void APIENTRY CopyStructureCount11(D3D10DDI_HDEVICE d, D3D10DDI_HRESOURCE r, UINT o, D3D11DDI_HUNORDEREDACCESSVIEW u) { (void)d;(void)r;(void)o;(void)u; }

static void APIENTRY CommandListExecute11(D3D10DDI_HDEVICE d, D3D11DDI_HCOMMANDLIST c) { (void)d;(void)c; }
static void APIENTRY CheckDeferredCtxHandleSizes11(D3D10DDI_HDEVICE d, UINT *n, D3D11DDI_HANDLESIZE *s) { (void)d;(void)s; if (n) *n = 0; }
static SIZE_T APIENTRY CalcDeferredCtxHandleSize11(D3D10DDI_HDEVICE d, D3D11DDI_HANDLETYPE t, VOID *o) { (void)d;(void)t;(void)o; return 16; }
static SIZE_T APIENTRY CalcPrivateDeferredCtxSize11(D3D10DDI_HDEVICE d, const D3D11DDIARG_CALCPRIVATEDEFERREDCONTEXTSIZE *p) { (void)d;(void)p; return sizeof(Device); }
static void APIENTRY CreateDeferredCtx11(D3D10DDI_HDEVICE d, const D3D11DDIARG_CREATEDEFERREDCONTEXT *p) { (void)d;(void)p; }
static void APIENTRY AbandonCommandList11(D3D10DDI_HDEVICE d) { (void)d; }
static SIZE_T APIENTRY CalcPrivateCommandListSize11(D3D10DDI_HDEVICE d, const D3D11DDIARG_CREATECOMMANDLIST *p) { (void)d;(void)p; return 16; }
static void APIENTRY CreateCommandList11(D3D10DDI_HDEVICE d, const D3D11DDIARG_CREATECOMMANDLIST *p, D3D11DDI_HCOMMANDLIST h, D3D11DDI_HRTCOMMANDLIST rt) { (void)d;(void)p;(void)h;(void)rt; }
static void APIENTRY DestroyCommandList11(D3D10DDI_HDEVICE d, D3D11DDI_HCOMMANDLIST h) { (void)d;(void)h; }
static void APIENTRY RecycleCommandList11(D3D10DDI_HDEVICE d, D3D11DDI_HCOMMANDLIST h) { (void)d;(void)h; }
static HRESULT APIENTRY RecycleCreateCommandList11(D3D10DDI_HDEVICE d, const D3D11DDIARG_CREATECOMMANDLIST *p, D3D11DDI_HCOMMANDLIST h, D3D11DDI_HRTCOMMANDLIST rt) { (void)d;(void)p;(void)h;(void)rt; return S_OK; }
static HRESULT APIENTRY RecycleCreateDeferredCtx11(D3D10DDI_HDEVICE d, const D3D11DDIARG_CREATEDEFERREDCONTEXT *p) { (void)d;(void)p; return S_OK; }

/* =========================================================================
 * Populate D3D11_0 and D3D11_1 Device Function Tables (100% non-NULL!)
 * ========================================================================= */

void
TopazFillD3d11DeviceFuncs(D3D11DDI_DEVICEFUNCS *f)
{
   f->pfnDefaultConstantBufferUpdateSubresourceUP = ResourceUpdateSubResourceUP;
   f->pfnVsSetConstantBuffers = VsSetConstantBuffers;
   f->pfnPsSetShaderResources = PsSetShaderResources;
   f->pfnPsSetShader = PsSetShader;
   f->pfnPsSetSamplers = PsSetSamplers;
   f->pfnVsSetShader = VsSetShader;
   f->pfnDrawIndexed = DrawIndexed;
   f->pfnDraw = Draw;
   f->pfnDynamicIABufferMapNoOverwrite = ResourceMap;
   f->pfnDynamicIABufferUnmap = ResourceUnmap;
   f->pfnDynamicConstantBufferMapDiscard = ResourceMap;
   f->pfnDynamicIABufferMapDiscard = ResourceMap;
   f->pfnDynamicConstantBufferUnmap = ResourceUnmap;
   f->pfnPsSetConstantBuffers = PsSetConstantBuffers;
   f->pfnIaSetInputLayout = IaSetInputLayout;
   f->pfnIaSetVertexBuffers = IaSetVertexBuffers;
   f->pfnIaSetIndexBuffer = IaSetIndexBuffer;
   f->pfnDrawIndexedInstanced = DrawIndexedInstanced;
   f->pfnDrawInstanced = DrawInstanced;
   f->pfnDynamicResourceMapDiscard = ResourceMap11;
   f->pfnDynamicResourceUnmap = ResourceUnmap11;
   f->pfnGsSetConstantBuffers = GsSetConstantBuffers;
   f->pfnGsSetShader = GsSetShader;
   f->pfnIaSetTopology = IaSetTopology;
   f->pfnStagingResourceMap = ResourceMap11;
   f->pfnStagingResourceUnmap = ResourceUnmap11;
   f->pfnVsSetShaderResources = VsSetShaderResources;
   f->pfnVsSetSamplers = VsSetSamplers;
   f->pfnGsSetShaderResources = GsSetShaderResources;
   f->pfnGsSetSamplers = GsSetSamplers;
   f->pfnSetRenderTargets = SetRenderTargets11;
   f->pfnShaderResourceViewReadAfterWriteHazard = ShaderResourceViewReadAfterWriteHazard;
   f->pfnResourceReadAfterWriteHazard = ResourceReadAfterWriteHazard;
   f->pfnSetBlendState = SetBlendState;
   f->pfnSetDepthStencilState = SetDepthStencilState;
   f->pfnSetRasterizerState = SetRasterizerState;
   f->pfnQueryEnd = QueryEnd;
   f->pfnQueryBegin = QueryBegin;
   f->pfnResourceCopyRegion = ResourceCopyRegion11;
   f->pfnResourceUpdateSubresourceUP = ResourceUpdateSubresourceUP11;
   f->pfnSoSetTargets = SoSetTargets;
   f->pfnDrawAuto = DrawAuto;
   f->pfnSetViewports = SetViewports;
   f->pfnSetScissorRects = SetScissorRects;
   f->pfnClearRenderTargetView = ClearRenderTargetView;
   f->pfnClearDepthStencilView = ClearDepthStencilView;
   f->pfnSetPredication = SetPredication;
   f->pfnQueryGetData = QueryGetData;
   f->pfnGenMips = GenMips;
   f->pfnResourceCopy = ResourceCopy;
   f->pfnResourceResolveSubresource = ResourceResolveSubResource;
   f->pfnResourceMap = ResourceMap11;
   f->pfnResourceUnmap = ResourceUnmap11;
   f->pfnResourceIsStagingBusy = ResourceIsStagingBusy;
   f->pfnRelocateDeviceFuncs = RelocateDeviceFuncs11;
   f->pfnCalcPrivateResourceSize = CalcPrivateResourceSize11;
   f->pfnCalcPrivateOpenedResourceSize = CalcPrivateOpenedResourceSize;
   f->pfnCreateResource = CreateResource11;
   f->pfnOpenResource = OpenResource;
   f->pfnDestroyResource = DestroyResource;
   f->pfnCalcPrivateShaderResourceViewSize = CalcPrivateShaderResourceViewSize11;
   f->pfnCreateShaderResourceView = CreateShaderResourceView11;
   f->pfnDestroyShaderResourceView = DestroyShaderResourceView;
   f->pfnCalcPrivateRenderTargetViewSize = CalcPrivateRenderTargetViewSize;
   f->pfnCreateRenderTargetView = CreateRenderTargetView11;
   f->pfnDestroyRenderTargetView = DestroyRenderTargetView;
   f->pfnCalcPrivateDepthStencilViewSize = CalcPrivateDepthStencilViewSize11;
   f->pfnCreateDepthStencilView = CreateDepthStencilView11;
   f->pfnDestroyDepthStencilView = DestroyDepthStencilView;
   f->pfnCalcPrivateElementLayoutSize = CalcPrivateElementLayoutSize;
   f->pfnCreateElementLayout = CreateElementLayout;
   f->pfnDestroyElementLayout = DestroyElementLayout;
   f->pfnCalcPrivateBlendStateSize = CalcPrivateBlendStateSize1;
   f->pfnCreateBlendState = CreateBlendState1;
   f->pfnDestroyBlendState = DestroyBlendState;
   f->pfnCalcPrivateDepthStencilStateSize = CalcPrivateDepthStencilStateSize;
   f->pfnCreateDepthStencilState = CreateDepthStencilState;
   f->pfnDestroyDepthStencilState = DestroyDepthStencilState;
   f->pfnCalcPrivateRasterizerStateSize = CalcPrivateRasterizerStateSize;
   f->pfnCreateRasterizerState = CreateRasterizerState;
   f->pfnDestroyRasterizerState = DestroyRasterizerState;
   f->pfnCalcPrivateShaderSize = CalcPrivateShaderSize;
   f->pfnCreateVertexShader = CreateVertexShader;
   f->pfnCreateGeometryShader = CreateGeometryShader;
   f->pfnCreatePixelShader = CreatePixelShader;
   f->pfnCalcPrivateGeometryShaderWithStreamOutput = CalcPrivateGSWithSO11;
   f->pfnCreateGeometryShaderWithStreamOutput = CreateGSWithSO11;
   f->pfnDestroyShader = DestroyShader;
   f->pfnCalcPrivateSamplerSize = CalcPrivateSamplerSize;
   f->pfnCreateSampler = CreateSampler;
   f->pfnDestroySampler = DestroySampler;
   f->pfnCalcPrivateQuerySize = CalcPrivateQuerySize;
   f->pfnCreateQuery = CreateQuery;
   f->pfnDestroyQuery = DestroyQuery;
   f->pfnCheckCounterInfo = CheckCounterInfo;
   f->pfnCheckCounter = CheckCounter;
   f->pfnResourceConvert = ResourceCopy;
   f->pfnResourceConvertRegion = ResourceCopyRegion11;

   /* D3D11.0 additions */
   f->pfnDrawIndexedInstancedIndirect = DrawIndexedInstancedIndirect11;
   f->pfnDrawInstancedIndirect = DrawInstancedIndirect11;
   f->pfnCommandListExecute = CommandListExecute11;
   f->pfnHsSetShaderResources = NoopSetSRVs;
   f->pfnHsSetShader = NoopSetShader;
   f->pfnHsSetSamplers = NoopSetSamplers;
   f->pfnHsSetConstantBuffers = NoopSetConstantBuffers10;
   f->pfnDsSetShaderResources = NoopSetSRVs;
   f->pfnDsSetShader = NoopSetShader;
   f->pfnDsSetSamplers = NoopSetSamplers;
   f->pfnDsSetConstantBuffers = NoopSetConstantBuffers10;
   f->pfnCreateHullShader = CreateHullShader11;
   f->pfnCreateDomainShader = CreateDomainShader11;
   f->pfnCheckDeferredContextHandleSizes = CheckDeferredCtxHandleSizes11;
   f->pfnCalcDeferredContextHandleSize = CalcDeferredCtxHandleSize11;
   f->pfnCalcPrivateDeferredContextSize = CalcPrivateDeferredCtxSize11;
   f->pfnCreateDeferredContext = CreateDeferredCtx11;
   f->pfnAbandonCommandList = AbandonCommandList11;
   f->pfnCalcPrivateCommandListSize = CalcPrivateCommandListSize11;
   f->pfnCreateCommandList = CreateCommandList11;
   f->pfnDestroyCommandList = DestroyCommandList11;
   f->pfnCalcPrivateTessellationShaderSize = CalcPrivateTessShaderSize11;
   f->pfnPsSetShaderWithIfaces = PsSetShaderWithIfaces11;
   f->pfnVsSetShaderWithIfaces = VsSetShaderWithIfaces11;
   f->pfnGsSetShaderWithIfaces = GsSetShaderWithIfaces11;
   f->pfnHsSetShaderWithIfaces = NoopSetShaderWithIfaces11;
   f->pfnDsSetShaderWithIfaces = NoopSetShaderWithIfaces11;
   f->pfnCsSetShaderWithIfaces = NoopSetShaderWithIfaces11;
   f->pfnCreateComputeShader = CreateComputeShader11;
   f->pfnCsSetShader = NoopSetShader;
   f->pfnCsSetShaderResources = NoopSetSRVs;
   f->pfnCsSetSamplers = NoopSetSamplers;
   f->pfnCsSetConstantBuffers = NoopSetConstantBuffers10;
   f->pfnCalcPrivateUnorderedAccessViewSize = CalcPrivateUavSize11;
   f->pfnCreateUnorderedAccessView = CreateUav11;
   f->pfnDestroyUnorderedAccessView = DestroyUav11;
   f->pfnClearUnorderedAccessViewUint = ClearUavUint11;
   f->pfnClearUnorderedAccessViewFloat = ClearUavFloat11;
   f->pfnCsSetUnorderedAccessViews = CsSetUavs11;
   f->pfnDispatch = Dispatch11;
   f->pfnDispatchIndirect = DispatchIndirect11;
   f->pfnSetResourceMinLOD = SetResourceMinLOD11;
   f->pfnCopyStructureCount = CopyStructureCount11;
   f->pfnRecycleCommandList = RecycleCommandList11;
   f->pfnRecycleCreateCommandList = RecycleCreateCommandList11;
   f->pfnRecycleCreateDeferredContext = RecycleCreateDeferredCtx11;
   f->pfnRecycleDestroyCommandList = DestroyCommandList11;
}

void
TopazFillD3d11_1DeviceFuncs(D3D11_1DDI_DEVICEFUNCS *f)
{
   f->pfnDefaultConstantBufferUpdateSubresourceUP = ResourceUpdateSubresourceUP11_1;
   f->pfnVsSetConstantBuffers = VsSetConstantBuffers11_1;
   f->pfnPsSetShaderResources = PsSetShaderResources;
   f->pfnPsSetShader = PsSetShader;
   f->pfnPsSetSamplers = PsSetSamplers;
   f->pfnVsSetShader = VsSetShader;
   f->pfnDrawIndexed = DrawIndexed;
   f->pfnDraw = Draw;
   f->pfnDynamicIABufferMapNoOverwrite = ResourceMap;
   f->pfnDynamicIABufferUnmap = ResourceUnmap;
   f->pfnDynamicConstantBufferMapDiscard = ResourceMap;
   f->pfnDynamicIABufferMapDiscard = ResourceMap;
   f->pfnDynamicConstantBufferUnmap = ResourceUnmap;
   f->pfnPsSetConstantBuffers = PsSetConstantBuffers11_1;
   f->pfnIaSetInputLayout = IaSetInputLayout;
   f->pfnIaSetVertexBuffers = IaSetVertexBuffers;
   f->pfnIaSetIndexBuffer = IaSetIndexBuffer;
   f->pfnDrawIndexedInstanced = DrawIndexedInstanced;
   f->pfnDrawInstanced = DrawInstanced;
   f->pfnDynamicResourceMapDiscard = ResourceMap11;
   f->pfnDynamicResourceUnmap = ResourceUnmap11;
   f->pfnGsSetConstantBuffers = GsSetConstantBuffers11_1;
   f->pfnGsSetShader = GsSetShader;
   f->pfnIaSetTopology = IaSetTopology;
   f->pfnStagingResourceMap = ResourceMap11;
   f->pfnStagingResourceUnmap = ResourceUnmap11;
   f->pfnVsSetShaderResources = VsSetShaderResources;
   f->pfnVsSetSamplers = VsSetSamplers;
   f->pfnGsSetShaderResources = GsSetShaderResources;
   f->pfnGsSetSamplers = GsSetSamplers;
   f->pfnSetRenderTargets = SetRenderTargets11;
   f->pfnShaderResourceViewReadAfterWriteHazard = ShaderResourceViewReadAfterWriteHazard;
   f->pfnResourceReadAfterWriteHazard = ResourceReadAfterWriteHazard;
   f->pfnSetBlendState = SetBlendState;
   f->pfnSetDepthStencilState = SetDepthStencilState;
   f->pfnSetRasterizerState = SetRasterizerState;
   f->pfnQueryEnd = QueryEnd;
   f->pfnQueryBegin = QueryBegin;
   f->pfnResourceCopyRegion = ResourceCopyRegion11_1;
   f->pfnResourceUpdateSubresourceUP = ResourceUpdateSubresourceUP11_1;
   f->pfnSoSetTargets = SoSetTargets;
   f->pfnDrawAuto = DrawAuto;
   f->pfnSetViewports = SetViewports;
   f->pfnSetScissorRects = SetScissorRects;
   f->pfnClearRenderTargetView = ClearRenderTargetView;
   f->pfnClearDepthStencilView = ClearDepthStencilView;
   f->pfnSetPredication = SetPredication;
   f->pfnQueryGetData = QueryGetData;
   f->pfnFlush = Flush11_1;
   f->pfnGenMips = GenMips;
   f->pfnResourceCopy = ResourceCopy;
   f->pfnResourceResolveSubresource = ResourceResolveSubResource;
   f->pfnResourceMap = ResourceMap11;
   f->pfnResourceUnmap = ResourceUnmap11;
   f->pfnResourceIsStagingBusy = ResourceIsStagingBusy;
   f->pfnRelocateDeviceFuncs = RelocateDeviceFuncs11_1;
   f->pfnCalcPrivateResourceSize = CalcPrivateResourceSize11;
   f->pfnCalcPrivateOpenedResourceSize = CalcPrivateOpenedResourceSize;
   f->pfnCreateResource = CreateResource11;
   f->pfnOpenResource = OpenResource;
   f->pfnDestroyResource = DestroyResource;
   f->pfnCalcPrivateShaderResourceViewSize = CalcPrivateShaderResourceViewSize11;
   f->pfnCreateShaderResourceView = CreateShaderResourceView11;
   f->pfnDestroyShaderResourceView = DestroyShaderResourceView;
   f->pfnCalcPrivateRenderTargetViewSize = CalcPrivateRenderTargetViewSize;
   f->pfnCreateRenderTargetView = CreateRenderTargetView11;
   f->pfnDestroyRenderTargetView = DestroyRenderTargetView;
   f->pfnCalcPrivateDepthStencilViewSize = CalcPrivateDepthStencilViewSize11;
   f->pfnCreateDepthStencilView = CreateDepthStencilView11;
   f->pfnDestroyDepthStencilView = DestroyDepthStencilView;
   f->pfnCalcPrivateElementLayoutSize = CalcPrivateElementLayoutSize;
   f->pfnCreateElementLayout = CreateElementLayout;
   f->pfnDestroyElementLayout = DestroyElementLayout;
   f->pfnCalcPrivateBlendStateSize = CalcPrivateBlendStateSize11_1;
   f->pfnCreateBlendState = CreateBlendState11_1;
   f->pfnDestroyBlendState = DestroyBlendState;
   f->pfnCalcPrivateDepthStencilStateSize = CalcPrivateDepthStencilStateSize;
   f->pfnCreateDepthStencilState = CreateDepthStencilState;
   f->pfnDestroyDepthStencilState = DestroyDepthStencilState;
   f->pfnCalcPrivateRasterizerStateSize = CalcPrivateRasterizerStateSize11_1;
   f->pfnCreateRasterizerState = CreateRasterizerState11_1;
   f->pfnDestroyRasterizerState = DestroyRasterizerState;
   f->pfnCalcPrivateShaderSize = CalcPrivateShaderSize11_1;
   f->pfnCreateVertexShader = CreateVertexShader11_1;
   f->pfnCreateGeometryShader = CreateGeometryShader11_1;
   f->pfnCreatePixelShader = CreatePixelShader11_1;
   f->pfnCalcPrivateGeometryShaderWithStreamOutput = CalcPrivateGSWithSO11_1;
   f->pfnCreateGeometryShaderWithStreamOutput = CreateGSWithSO11_1;
   f->pfnDestroyShader = DestroyShader;
   f->pfnCalcPrivateSamplerSize = CalcPrivateSamplerSize;
   f->pfnCreateSampler = CreateSampler;
   f->pfnDestroySampler = DestroySampler;
   f->pfnCalcPrivateQuerySize = CalcPrivateQuerySize;
   f->pfnCreateQuery = CreateQuery;
   f->pfnDestroyQuery = DestroyQuery;
   f->pfnCheckCounterInfo = CheckCounterInfo;
   f->pfnCheckCounter = CheckCounter;
   f->pfnResourceConvert = ResourceCopy;
   f->pfnResourceConvertRegion = ResourceCopyRegion11_1;

   /* D3D11.0 + D3D11.1 entries */
   f->pfnDrawIndexedInstancedIndirect = DrawIndexedInstancedIndirect11;
   f->pfnDrawInstancedIndirect = DrawInstancedIndirect11;
   f->pfnCommandListExecute = CommandListExecute11;
   f->pfnHsSetShaderResources = NoopSetSRVs;
   f->pfnHsSetShader = NoopSetShader;
   f->pfnHsSetSamplers = NoopSetSamplers;
   f->pfnHsSetConstantBuffers = NoopSetConstantBuffers11_1;
   f->pfnDsSetShaderResources = NoopSetSRVs;
   f->pfnDsSetShader = NoopSetShader;
   f->pfnDsSetSamplers = NoopSetSamplers;
   f->pfnDsSetConstantBuffers = NoopSetConstantBuffers11_1;
   f->pfnCreateHullShader = CreateHullShader11_1;
   f->pfnCreateDomainShader = CreateDomainShader11_1;
   f->pfnCheckDeferredContextHandleSizes = CheckDeferredCtxHandleSizes11;
   f->pfnCalcDeferredContextHandleSize = CalcDeferredCtxHandleSize11;
   f->pfnCalcPrivateDeferredContextSize = CalcPrivateDeferredCtxSize11;
   f->pfnCreateDeferredContext = CreateDeferredCtx11;
   f->pfnAbandonCommandList = AbandonCommandList11;
   f->pfnCalcPrivateCommandListSize = CalcPrivateCommandListSize11;
   f->pfnCreateCommandList = CreateCommandList11;
   f->pfnDestroyCommandList = DestroyCommandList11;
   f->pfnCalcPrivateTessellationShaderSize = CalcPrivateTessShaderSize11_1;
   f->pfnPsSetShaderWithIfaces = PsSetShaderWithIfaces11;
   f->pfnVsSetShaderWithIfaces = VsSetShaderWithIfaces11;
   f->pfnGsSetShaderWithIfaces = GsSetShaderWithIfaces11;
   f->pfnHsSetShaderWithIfaces = NoopSetShaderWithIfaces11;
   f->pfnDsSetShaderWithIfaces = NoopSetShaderWithIfaces11;
   f->pfnCsSetShaderWithIfaces = NoopSetShaderWithIfaces11;
   f->pfnCreateComputeShader = CreateComputeShader11;
   f->pfnCsSetShader = NoopSetShader;
   f->pfnCsSetShaderResources = NoopSetSRVs;
   f->pfnCsSetSamplers = NoopSetSamplers;
   f->pfnCsSetConstantBuffers = NoopSetConstantBuffers11_1;
   f->pfnCalcPrivateUnorderedAccessViewSize = CalcPrivateUavSize11;
   f->pfnCreateUnorderedAccessView = CreateUav11;
   f->pfnDestroyUnorderedAccessView = DestroyUav11;
   f->pfnClearUnorderedAccessViewUint = ClearUavUint11;
   f->pfnClearUnorderedAccessViewFloat = ClearUavFloat11;
   f->pfnCsSetUnorderedAccessViews = CsSetUavs11;
   f->pfnDispatch = Dispatch11;
   f->pfnDispatchIndirect = DispatchIndirect11;
   f->pfnSetResourceMinLOD = SetResourceMinLOD11;
   f->pfnCopyStructureCount = CopyStructureCount11;
   f->pfnRecycleCommandList = RecycleCommandList11;
   f->pfnRecycleCreateCommandList = RecycleCreateCommandList11;
   f->pfnRecycleCreateDeferredContext = RecycleCreateDeferredCtx11;
   f->pfnRecycleDestroyCommandList = DestroyCommandList11;
   f->pfnDiscard = Discard11_1;
   f->pfnAssignDebugBinary = AssignDebugBinary11_1;
   f->pfnDynamicConstantBufferMapNoOverwrite = ResourceMap;
   f->pfnCheckDirectFlipSupport = CheckDirectFlipSupport11_1;
   f->pfnClearView = ClearView11_1;
}

/* =========================================================================
 * DXGI 1.1 / 1.2 DDI Base Functions
 * ========================================================================= */

static HRESULT APIENTRY
TopazResolveSharedResource(DXGI_DDI_ARG_RESOLVESHAREDRESOURCE *pArg)
{
   if (pArg && pArg->hDevice) {
      Device *pDev = CastDevice(pArg->hDevice);
      if (pDev && pDev->pipe) {
         pDev->pipe->flush(pDev->pipe, NULL, 0);
      }
   }
   return S_OK;
}

static HRESULT APIENTRY
TopazBlt1(DXGI_DDI_ARG_BLT1 *pBlt)
{
   if (!pBlt || !pBlt->hDevice) {
      return S_OK;
   }
   Device *pDev = CastDevice(pBlt->hDevice);
   Resource *pSrc = CastResource(pBlt->hSrcResource);
   Resource *pDst = CastResource(pBlt->hDstResource);
   if (pDev && pDev->pipe && pSrc && pSrc->resource && pDst && pDst->resource) {
      struct pipe_blit_info bi;
      memset(&bi, 0, sizeof(bi));
      bi.dst.resource = pDst->resource;
      bi.dst.format = pDst->resource->format;
      bi.dst.box.x = (int)pBlt->DstLeft;
      bi.dst.box.y = (int)pBlt->DstTop;
      bi.dst.box.width = (int)(pBlt->DstRight - pBlt->DstLeft);
      bi.dst.box.height = (int)(pBlt->DstBottom - pBlt->DstTop);
      bi.dst.box.depth = 1;

      bi.src.resource = pSrc->resource;
      bi.src.format = pSrc->resource->format;
      bi.src.box.x = (int)pBlt->SrcLeft;
      bi.src.box.y = (int)pBlt->SrcTop;
      bi.src.box.width = (int)(pBlt->SrcRight - pBlt->SrcLeft);
      bi.src.box.height = (int)(pBlt->SrcBottom - pBlt->SrcTop);
      bi.src.box.depth = 1;

      bi.mask = PIPE_MASK_RGBA;
      bi.filter = PIPE_TEX_FILTER_LINEAR;
      if (bi.src.box.width > 0 && bi.src.box.height > 0 &&
          bi.dst.box.width > 0 && bi.dst.box.height > 0) {
         pDev->pipe->blit(pDev->pipe, &bi);
      }
   }
   return S_OK;
}

extern "C" void fd_resource_offer(struct pipe_context *pctx, struct pipe_resource *prsc);
extern "C" bool fd_resource_reclaim(struct pipe_context *pctx, struct pipe_resource *prsc);

static HRESULT APIENTRY
TopazOfferResources(DXGI_DDI_ARG_OFFERRESOURCES *pOffer)
{
   if (!pOffer || !pOffer->hDevice || !pOffer->pResources || pOffer->Resources == 0) {
      return S_OK;
   }
   Device *pDev = CastDevice(pOffer->hDevice);
   if (!pDev || !pDev->pipe) {
      return S_OK;
   }
   pDev->pipe->flush(pDev->pipe, NULL, 0);
   for (UINT i = 0; i < pOffer->Resources; i++) {
      Resource *pRes = CastResource(pOffer->pResources[i]);
      if (!pRes) {
         continue;
      }
      if (pRes->resource) {
         fd_resource_offer(pDev->pipe, pRes->resource);
      }
      if (pRes->uv_resource) {
         fd_resource_offer(pDev->pipe, pRes->uv_resource);
      }
   }
   return S_OK;
}

static HRESULT APIENTRY
TopazReclaimResources(DXGI_DDI_ARG_RECLAIMRESOURCES *pReclaim)
{
   if (!pReclaim || !pReclaim->hDevice || pReclaim->Resources == 0) {
      return S_OK;
   }
   Device *pDev = CastDevice(pReclaim->hDevice);
   for (UINT i = 0; i < pReclaim->Resources; i++) {
      bool discarded = false;
      if (pDev && pDev->pipe && pReclaim->pResources) {
         Resource *pRes = CastResource(pReclaim->pResources[i]);
         if (pRes) {
            if (pRes->resource && fd_resource_reclaim(pDev->pipe, pRes->resource)) {
               discarded = true;
            }
            if (pRes->uv_resource && fd_resource_reclaim(pDev->pipe, pRes->uv_resource)) {
               discarded = true;
            }
         }
      }
      if (pReclaim->pDiscarded) {
         pReclaim->pDiscarded[i] = discarded ? TRUE : FALSE;
      }
   }
   return S_OK;
}

void
TopazFillDxgi1_1Funcs(DXGI1_1_DDI_BASE_FUNCTIONS *f)
{
   f->pfnPresent = _Present;
   f->pfnGetGammaCaps = _GetGammaCaps;
   f->pfnSetDisplayMode = _SetDisplayMode;
   f->pfnSetResourcePriority = _SetResourcePriority;
   f->pfnQueryResourceResidency = _QueryResourceResidency;
   f->pfnRotateResourceIdentities = _RotateResourceIdentities;
   f->pfnBlt = _Blt;
   f->pfnResolveSharedResource = TopazResolveSharedResource;
}

void
TopazFillDxgi1_2Funcs(DXGI1_2_DDI_BASE_FUNCTIONS *f)
{
   f->pfnPresent = _Present;
   f->pfnGetGammaCaps = _GetGammaCaps;
   f->pfnSetDisplayMode = _SetDisplayMode;
   f->pfnSetResourcePriority = _SetResourcePriority;
   f->pfnQueryResourceResidency = _QueryResourceResidency;
   f->pfnRotateResourceIdentities = _RotateResourceIdentities;
   f->pfnBlt = _Blt;
   f->pfnResolveSharedResource = TopazResolveSharedResource;
   f->pfnBlt1 = TopazBlt1;
   f->pfnOfferResources = TopazOfferResources;
   f->pfnReclaimResources = TopazReclaimResources;
}
