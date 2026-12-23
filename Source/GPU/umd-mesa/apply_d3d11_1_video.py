#!/usr/bin/env python3
r"""
apply_d3d11_1_video.py - Surgical Pillar 2 + Pillar 4 overlay patcher for
max8rr8/mesa (branch viogpu_win) src/gallium/frontends/d3d10umd/.

Enables:
  - D3D10_1 + D3D11_0 + D3D11_1 DDI (D3D_FEATURE_LEVEL_10_0..11_1)
  - Real GetCaps (3DPIPELINESUPPORT 10_0..11_1, TBDR=TRUE, LogicOp=TRUE, FREETHREADED)
  - Full DXGI 1.1 / 1.2 DDI (ResolveSharedResource, Blt1, Offer/Reclaim)
  - D3D11.1 Hardware Video Decoder + Video Processor DDI via ppfnRetrieveSubObject
    (D3D11_1DDI_VIDEO_FUNCTIONS -> \\.\QcomIris SM8550 Iris v3 VPU)
  - Dual-plane NV12 / P010 resource + SRV support (Y plane + UV plane)
  - BC6H / BC7 / NV12 / P010 format translation & CheckFormatSupport
  - SM 4.1 / SM 5.0 shader bytecode parsing & TGSI translation
"""
import sys
from pathlib import Path


def replace_once(path: Path, old: str, new: str, label: str) -> None:
    text = path.read_text()
    if new in text:
        print(f"  [already applied] {path.name}: {label}")
        return
    if old not in text:
        raise RuntimeError(f"PATCH FAILED in {path}: missing anchor for {label!r}")
    path.write_text(text.replace(old, new, 1))
    print(f"  [patched] {path.name}: {label}")


def main() -> None:
    root = Path(sys.argv[1])
    umd = root / "src/gallium/frontends/d3d10umd" if (root / "src/gallium/frontends/d3d10umd").is_dir() else root

    # 1. State.h: enable D3D10_1 + D3D11, add uv_resource to Resource & is_uv_plane to ShaderResourceView
    state_h = umd / "State.h"
    replace_once(
        state_h,
        "#define SUPPORT_D3D10_1 0\n#define SUPPORT_D3D11 0",
        "#define SUPPORT_D3D10_1 1\n#define SUPPORT_D3D11 1",
        "enable SUPPORT_D3D10_1 and SUPPORT_D3D11",
    )
    replace_once(
        state_h,
        "   struct pipe_resource *resource;\n",
        "   struct pipe_resource *resource;\n"
        "   struct pipe_resource *uv_resource; /* NV12/P010 chroma plane */\n"
        "   void *nv12_map_buf;\n"
        "   size_t nv12_map_cap;\n"
        "   UINT nv12_map_pitch;\n"
        "   UINT nv12_map_subres;\n"
        "   bool nv12_map_write;\n"
        "   bool nv12_mapped;\n",
        "Resource::uv_resource + NV12 shadow map state",
    )
    replace_once(
        state_h,
        "struct RenderTargetView\n{\n   struct pipe_surface *surface;\n   Resource *resource;\n   D3D10DDI_HRTRENDERTARGETVIEW hRTRenderTargetView;\n};",
        "struct RenderTargetView\n{\n   struct pipe_surface *surface;\n   Resource *resource;\n   D3D10DDI_HRTRENDERTARGETVIEW hRTRenderTargetView;\n   bool is_uv_plane;\n};",
        "RenderTargetView::is_uv_plane",
    )
    replace_once(
        state_h,
        "struct ShaderResourceView\n{\n   struct pipe_sampler_view *handle;\n   Resource *resource;\n};",
        "struct ShaderResourceView\n{\n   struct pipe_sampler_view *handle;\n   Resource *resource;\n   bool is_uv_plane;\n};",
        "ShaderResourceView::is_uv_plane",
    )
    replace_once(
        state_h,
        "struct pipe_resource *TopazWddmOpen(Device *pDevice, const D3D10DDIARG_OPENRESOURCE *pOpen, D3DKMT_HANDLE *phAllocation);",
        "struct pipe_resource *TopazWddmOpen(Device *pDevice, const D3D10DDIARG_OPENRESOURCE *pOpen, D3DKMT_HANDLE *phAllocation);\n"
        "void TopazWddmOpenExtra(Device *pDevice, const D3D10DDIARG_OPENRESOURCE *pOpen, Resource *pResource);",
        "State.h declare TopazWddmOpenExtra",
    )

    # 2. Adapter.cpp: advertise D3D10_1 + D3D11_0 + D3D11_1 and wire TopazGetCaps
    adapter_cpp = umd / "Adapter.cpp"
    replace_once(
        adapter_cpp,
        '#include "Device.h"\n',
        '#include "Device.h"\n#include "TopazD3d11_1.h"\n',
        "include TopazD3d11_1.h",
    )
    replace_once(
        adapter_cpp,
        "#if SUPPORT_D3D11\n   case D3D11_0_DDI_INTERFACE_VERSION:\n   case D3D11_0_7_DDI_INTERFACE_VERSION:\n#endif",
        "#if SUPPORT_D3D11\n   case D3D11_0_DDI_INTERFACE_VERSION:\n   case D3D11_0_7_DDI_INTERFACE_VERSION:\n   case D3D11_1_DDI_INTERFACE_VERSION:\n#endif",
        "OpenAdapter10 accept D3D11_1",
    )
    replace_once(
        adapter_cpp,
        "#if SUPPORT_D3D11\n   D3D11_0_DDI_SUPPORTED,\n   D3D11_0_7_DDI_SUPPORTED,\n#endif",
        "#if SUPPORT_D3D11\n   D3D11_0_DDI_SUPPORTED,\n   D3D11_0_7_DDI_SUPPORTED,\n   D3D11_1_DDI_SUPPORTED,\n#endif",
        "SupportedDDIInterfaceVersions add D3D11_1",
    )
    replace_once(
        adapter_cpp,
        "   memset(pData->pData, 0, pData->DataSize);\n   return S_OK;",
        "   return TopazGetCaps(hAdapter, pData);",
        "GetCaps -> TopazGetCaps",
    )
    replace_once(
        adapter_cpp,
        "   HRESULT hr = OpenAdapterCommon(pOpenData);\n",
        "   TopazBootTrace(\"OpenAdapter10_2 if=0x%08x ver=0x%08x\\n\", pOpenData->Interface, pOpenData->Version);\n"
        "   HRESULT hr = OpenAdapterCommon(pOpenData);\n",
        "OpenAdapter10_2 trace",
    )
    replace_once(
        adapter_cpp,
        "   if (pSupportedDDIInterfaceVersions) {\n"
        "      memcpy(pSupportedDDIInterfaceVersions,\n"
        "             SupportedDDIInterfaceVersions,\n"
        "             sizeof SupportedDDIInterfaceVersions);\n"
        "   }",
        "   if (pSupportedDDIInterfaceVersions) {\n"
        "      memcpy(pSupportedDDIInterfaceVersions,\n"
        "             SupportedDDIInterfaceVersions,\n"
        "             sizeof SupportedDDIInterfaceVersions);\n"
        "      TopazBootTrace(\"GetSupportedVersions -> %u entries (max=0x%016llx)\\n\",\n"
        "                     *puEntries, (unsigned long long)SupportedDDIInterfaceVersions[ARRAYSIZE(SupportedDDIInterfaceVersions) - 1]);\n"
        "   }",
        "GetSupportedVersions trace",
    )

    # 3. Device.cpp: D3D11_0 / D3D11_1 CreateDevice + RetrieveSubObject + CheckFormatSupport
    device_cpp = umd / "Device.cpp"
    replace_once(
        device_cpp,
        '#include "Format.h"\n',
        '#include "Format.h"\n#include "TopazD3d11_1.h"\n#include "TopazD3d11Video.h"\n',
        "include TopazD3d11_1.h + TopazD3d11Video.h",
    )
    replace_once(
        device_cpp,
        "#if SUPPORT_D3D10_1\n   case D3D10_1_DDI_INTERFACE_VERSION:\n   case D3D10_1_x_DDI_INTERFACE_VERSION:\n   case D3D10_1_7_DDI_INTERFACE_VERSION:\n#endif",
        "#if SUPPORT_D3D10_1\n   case D3D10_1_DDI_INTERFACE_VERSION:\n   case D3D10_1_x_DDI_INTERFACE_VERSION:\n   case D3D10_1_7_DDI_INTERFACE_VERSION:\n#endif\n#if SUPPORT_D3D11\n   case D3D11_0_DDI_INTERFACE_VERSION:\n   case D3D11_0_7_DDI_INTERFACE_VERSION:\n   case D3D11_1_DDI_INTERFACE_VERSION:\n#endif",
        "CreateDevice accept D3D11_0 + D3D11_1",
    )
    replace_once(
        device_cpp,
        "   switch (pCreateData->Interface) {\n",
        "   TopazBootTrace(\"CreateDevice ENTER if=0x%08x ver=0x%08x flags=0x%08x\\n\",\n"
        "                  pCreateData->Interface, pCreateData->Version, pCreateData->Flags);\n"
        "   switch (pCreateData->Interface) {\n",
        "CreateDevice entry trace",
    )
    replace_once(
        device_cpp,
        "   struct pipe_screen *screen = d3d10_create_screen(&pDevice->device.base);\n",
        "   struct pipe_screen *screen = d3d10_create_screen(&pDevice->device.base);\n"
        "   TopazBootTrace(\"CreateDevice screen=%p\\n\", screen);\n"
        "   if (!screen) {\n"
        "      mtx_destroy(&pDevice->CreateResourceMtx);\n"
        "      return E_FAIL;\n"
        "   }\n",
        "CreateDevice NULL screen guard + trace",
    )
    old_fill_block = """   /*
    * Fill in the D3D10 DDI functions
    */
   D3D10DDI_DEVICEFUNCS *pDeviceFuncs = pCreateData->pDeviceFuncs;"""
    new_fill_block = """   /*
    * Fill in D3D11.1 / D3D11.0 / D3D10.1 / D3D10.0 DDI function tables
    */
#if SUPPORT_D3D11
   if (pCreateData->Interface == D3D11_1_DDI_INTERFACE_VERSION) {
      D3D11_1DDI_DEVICEFUNCS *f = pCreateData->p11_1DeviceFuncs;
      TopazFillD3d11_1DeviceFuncs(f);
      f->pfnCheckFormatSupport = CheckFormatSupport;
      f->pfnCheckMultisampleQualityLevels = CheckMultisampleQualityLevels;
      f->pfnDestroyDevice = DestroyDevice;
      f->pfnSetTextFilterSize = SetTextFilterSize;
      TopazFillDxgi1_2Funcs(pCreateData->DXGIBaseDDI.pDXGIDDIBaseFunctions3);
      if (pCreateData->ppfnRetrieveSubObject) {
         *pCreateData->ppfnRetrieveSubObject = TopazRetrieveSubObject;
      }
      TopazBootTrace("CreateDevice: D3D11.1 DDI + Video SubObject ready (subObj=%p)\\n",
                     pCreateData->ppfnRetrieveSubObject);
      return S_OK;
   }
   if (pCreateData->Interface == D3D11_0_DDI_INTERFACE_VERSION ||
       pCreateData->Interface == D3D11_0_7_DDI_INTERFACE_VERSION) {
      D3D11DDI_DEVICEFUNCS *f = pCreateData->p11DeviceFuncs;
      TopazFillD3d11DeviceFuncs(f);
      f->pfnFlush = Flush;
      f->pfnCheckFormatSupport = CheckFormatSupport;
      f->pfnCheckMultisampleQualityLevels = CheckMultisampleQualityLevels;
      f->pfnDestroyDevice = DestroyDevice;
      f->pfnSetTextFilterSize = SetTextFilterSize;
      TopazFillDxgi1_1Funcs(pCreateData->DXGIBaseDDI.pDXGIDDIBaseFunctions2);
      TopazBootTrace("CreateDevice: D3D11.0 DDI ready\\n");
      return S_OK;
   }
#endif

   /*
    * Fill in the D3D10 DDI functions
    */
   D3D10DDI_DEVICEFUNCS *pDeviceFuncs = pCreateData->pDeviceFuncs;"""
    replace_once(device_cpp, old_fill_block, new_fill_block, "branch D3D11.1 and D3D11.0 tables")

    replace_once(
        device_cpp,
        "   pCreateData->DXGIBaseDDI.pDXGIDDIBaseFunctions->pfnBlt =\n      _Blt;\n\n   return S_OK;",
        "   pCreateData->DXGIBaseDDI.pDXGIDDIBaseFunctions->pfnBlt =\n      _Blt;\n"
        "   if (pCreateData->Interface == D3D10_1_DDI_INTERFACE_VERSION ||\n"
        "       pCreateData->Interface == D3D10_1_x_DDI_INTERFACE_VERSION ||\n"
        "       pCreateData->Interface == D3D10_1_7_DDI_INTERFACE_VERSION) {\n"
        "      TopazFillDxgi1_1Funcs(pCreateData->DXGIBaseDDI.pDXGIDDIBaseFunctions2);\n"
        "   }\n\n   return S_OK;",
        "DXGI 1.1 ResolveSharedResource for D3D10.1",
    )

    replace_once(
        device_cpp,
        "   if (Format == DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM) {\n"
        "      /*\n"
        "       * We only need to support creation.\n"
        "       * http://msdn.microsoft.com/en-us/library/windows/hardware/ff552818.aspx\n"
        "       */\n"
        "      return;\n"
        "   }",
        "   if (Format == DXGI_FORMAT_NV12 || Format == DXGI_FORMAT_P010) {\n"
        "      *pFormatCaps = D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE |\n"
        "                     D3D11_1DDI_FORMAT_SUPPORT_DECODER_OUTPUT |\n"
        "                     D3D11_1DDI_FORMAT_SUPPORT_VIDEO_PROCESSOR_INPUT |\n"
        "                     D3D11_1DDI_FORMAT_SUPPORT_VIDEO_PROCESSOR_OUTPUT |\n"
        "                     D3D11_1DDI_FORMAT_SUPPORT_VIDEO_ENCODER;\n"
        "      return;\n"
        "   }\n\n"
        "   if (Format == DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM) {\n"
        "      /*\n"
        "       * We only need to support creation.\n"
        "       * http://msdn.microsoft.com/en-us/library/windows/hardware/ff552818.aspx\n"
        "       */\n"
        "      return;\n"
        "   }",
        "CheckFormatSupport NV12/P010",
    )
    replace_once(
        device_cpp,
        "      *pFormatCaps |= D3D10_DDI_FORMAT_SUPPORT_BLENDABLE;\n",
        "      *pFormatCaps |= D3D10_DDI_FORMAT_SUPPORT_BLENDABLE |\n"
        "                      D3D11_1DDI_FORMAT_SUPPORT_OUTPUT_MERGER_LOGIC_OP;\n"
        "      if (Format == DXGI_FORMAT_B8G8R8A8_UNORM || Format == DXGI_FORMAT_B8G8R8X8_UNORM ||\n"
        "          Format == DXGI_FORMAT_R8G8B8A8_UNORM || Format == DXGI_FORMAT_R10G10B10A2_UNORM) {\n"
        "         *pFormatCaps |= D3D11_1DDI_FORMAT_SUPPORT_VIDEO_PROCESSOR_INPUT |\n"
        "                         D3D11_1DDI_FORMAT_SUPPORT_VIDEO_PROCESSOR_OUTPUT |\n"
        "                         D3D11_1DDI_FORMAT_SUPPORT_DISPLAY;\n"
        "      }\n",
        "CheckFormatSupport D3D11.1 VP + LogicOp",
    )
    replace_once(
        device_cpp,
        "      *pFormatCaps |= D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE;\n",
        "      *pFormatCaps |= D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE |\n"
        "                      D3D11_1DDI_FORMAT_SUPPORT_SHADER_GATHER |\n"
        "                      D3D11_1DDI_FORMAT_SUPPORT_BUFFER |\n"
        "                      D3D11_1DDI_FORMAT_SUPPORT_VERTEX_BUFFER;\n",
        "CheckFormatSupport D3D11.1 gather/buffer/vb",
    )

    # 4. Format.cpp: add BC6H, BC7, NV12, P010
    format_cpp = umd / "Format.cpp"
    replace_once(
        format_cpp,
        "   case DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM:\n      return PIPE_FORMAT_R10G10B10A2_UNORM;",
        "   case DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM:\n      return PIPE_FORMAT_R10G10B10A2_UNORM;\n"
        "   case DXGI_FORMAT_BC6H_TYPELESS:\n"
        "   case DXGI_FORMAT_BC6H_UF16:\n"
        "      return PIPE_FORMAT_BPTC_RGB_UFLOAT;\n"
        "   case DXGI_FORMAT_BC6H_SF16:\n"
        "      return PIPE_FORMAT_BPTC_RGB_FLOAT;\n"
        "   case DXGI_FORMAT_BC7_TYPELESS:\n"
        "   case DXGI_FORMAT_BC7_UNORM:\n"
        "      return PIPE_FORMAT_BPTC_RGBA_UNORM;\n"
        "   case DXGI_FORMAT_BC7_UNORM_SRGB:\n"
        "      return PIPE_FORMAT_BPTC_SRGBA;\n"
        "   case DXGI_FORMAT_NV12:\n"
        "      return PIPE_FORMAT_NV12;\n"
        "   case DXGI_FORMAT_P010:\n"
        "      return PIPE_FORMAT_P010;",
        "FormatTranslate BC6H/BC7/NV12/P010",
    )
    replace_once(
        format_cpp,
        "   case PIPE_FORMAT_B8G8R8X8_SRGB:\n      return DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;",
        "   case PIPE_FORMAT_B8G8R8X8_SRGB:\n      return DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;\n"
        "   case PIPE_FORMAT_BPTC_RGB_UFLOAT:\n      return DXGI_FORMAT_BC6H_UF16;\n"
        "   case PIPE_FORMAT_BPTC_RGB_FLOAT:\n      return DXGI_FORMAT_BC6H_SF16;\n"
        "   case PIPE_FORMAT_BPTC_RGBA_UNORM:\n      return DXGI_FORMAT_BC7_UNORM;\n"
        "   case PIPE_FORMAT_BPTC_SRGBA:\n      return DXGI_FORMAT_BC7_UNORM_SRGB;\n"
        "   case PIPE_FORMAT_NV12:\n      return DXGI_FORMAT_NV12;\n"
        "   case PIPE_FORMAT_P010:\n      return DXGI_FORMAT_P010;",
        "FormatDeTranslate BC6H/BC7/NV12/P010",
    )

    # 5. Resource.cpp: free uv_resource + NV12 map shadow buf on DestroyResource, copy uv_resource on ResourceCopy
    res_cpp = umd / "Resource.cpp"
    replace_once(
        res_cpp,
        "   pipe_resource_reference(&pResource->resource, NULL);",
        "   free(pResource->nv12_map_buf);\n"
        "   pResource->nv12_map_buf = NULL;\n"
        "   pResource->nv12_map_cap = 0;\n"
        "   pResource->nv12_mapped = false;\n"
        "   pipe_resource_reference(&pResource->uv_resource, NULL);\n"
        "   pipe_resource_reference(&pResource->resource, NULL);",
        "DestroyResource release nv12_map_buf + uv_resource",
    )
    replace_once(
        res_cpp,
        "   pResource->Format = FormatDeTranslate(pResource->resource->format);",
        "   pResource->Format = FormatDeTranslate(pResource->resource->format);\n"
        "   TopazWddmOpenExtra(pDevice, pOpenResource, pResource);",
        "OpenResource import NV12/P010 UV plane via TopazWddmOpenExtra",
    )
    # 5b. OutputMerger.cpp: respect is_uv_plane in GetPipeRenderTargetView & init in CreateRenderTargetView
    om_cpp = umd / "OutputMerger.cpp"
    replace_once(
        om_cpp,
        "   if (currentSurface->texture != res->resource) {\n"
        "      struct pipe_context *pipe = currentSurface->context;\n"
        "      struct pipe_surface *newSurface = pipe->create_surface(pipe, res->resource, currentSurface);",
        "   struct pipe_resource *expectedTex = (pRenderTargetView->is_uv_plane && res->uv_resource) ? res->uv_resource : res->resource;\n"
        "   if (currentSurface->texture != expectedTex) {\n"
        "      struct pipe_context *pipe = currentSurface->context;\n"
        "      struct pipe_surface *newSurface = pipe->create_surface(pipe, expectedTex, currentSurface);",
        "OutputMerger GetPipeRenderTargetView respect NV12/P010 UV plane",
    )
    replace_once(
        om_cpp,
        "   pRTView->resource = CastResource(pCreateRenderTargetView->hDrvResource);\n",
        "   pRTView->resource = CastResource(pCreateRenderTargetView->hDrvResource);\n"
        "   pRTView->is_uv_plane = false;\n",
        "OutputMerger CreateRenderTargetView init is_uv_plane",
    )
    replace_once(
        res_cpp,
        "   compatible = areResourcesCompatible(src_resource, dst_resource);",
        "   if (pDstResource->uv_resource && pSrcResource->uv_resource) {\n"
        "      struct pipe_box uvBox;\n"
        "      memset(&uvBox, 0, sizeof(uvBox));\n"
        "      uvBox.width = pSrcResource->uv_resource->width0;\n"
        "      uvBox.height = pSrcResource->uv_resource->height0;\n"
        "      uvBox.depth = pSrcResource->uv_resource->array_size;\n"
        "      pipe->resource_copy_region(pipe, pDstResource->uv_resource, 0, 0, 0, 0, pSrcResource->uv_resource, 0, &uvBox);\n"
        "   }\n"
        "   compatible = areResourcesCompatible(src_resource, dst_resource);",
        "ResourceCopy dual-plane UV copy",
    )

    # 6. Shader.cpp: respect is_uv_plane in GetPipeShaderResourceView
    shader_cpp = umd / "Shader.cpp"
    replace_once(
        shader_cpp,
        "   if (currentSurface->texture != res->resource) {\n"
        "      struct pipe_context *pipe = currentSurface->context;\n"
        "      struct pipe_sampler_view *newView = pipe->create_sampler_view(pipe, res->resource, currentSurface);",
        "   struct pipe_resource *expectedTex = (pShaderResourceView->is_uv_plane && res->uv_resource) ? res->uv_resource : res->resource;\n"
        "   if (currentSurface->texture != expectedTex) {\n"
        "      struct pipe_context *pipe = currentSurface->context;\n"
        "      struct pipe_sampler_view *newView = pipe->create_sampler_view(pipe, expectedTex, currentSurface);",
        "GetPipeShaderResourceView respect NV12/P010 UV plane",
    )

    # 7. ShaderParse.c: SM 4.1 + SM 5.0 opcode_info entries + chained extended opcodes + trailing dwords
    sp_c = umd / "ShaderParse.c"
    replace_once(
        sp_c,
        "   {_(D3D10_1_SB_OPCODE_LOD),                            0, 0, OP_NOT_DONE},\n"
        "   {_(D3D10_1_SB_OPCODE_GATHER4),                        0, 0, OP_NOT_DONE},\n"
        "   {_(D3D10_1_SB_OPCODE_SAMPLE_POS),                     0, 0, OP_NOT_DONE},\n"
        "   {_(D3D10_1_SB_OPCODE_SAMPLE_INFO),                    0, 0, OP_NOT_DONE}\n"
        "};",
        "   [D3D10_1_SB_OPCODE_LOD]                            = {_(D3D10_1_SB_OPCODE_LOD),                            1, 3, 0},\n"
        "   [D3D10_1_SB_OPCODE_GATHER4]                        = {_(D3D10_1_SB_OPCODE_GATHER4),                        1, 3, 0},\n"
        "   [D3D10_1_SB_OPCODE_SAMPLE_POS]                     = {_(D3D10_1_SB_OPCODE_SAMPLE_POS),                     1, 2, 0},\n"
        "   [D3D10_1_SB_OPCODE_SAMPLE_INFO]                    = {_(D3D10_1_SB_OPCODE_SAMPLE_INFO),                    1, 1, 0},\n"
        "   [D3D11_SB_OPCODE_DERIV_RTX_COARSE]                 = {_(D3D11_SB_OPCODE_DERIV_RTX_COARSE),                 1, 1, OP_SATURATE},\n"
        "   [D3D11_SB_OPCODE_DERIV_RTX_FINE]                   = {_(D3D11_SB_OPCODE_DERIV_RTX_FINE),                   1, 1, OP_SATURATE},\n"
        "   [D3D11_SB_OPCODE_DERIV_RTY_COARSE]                 = {_(D3D11_SB_OPCODE_DERIV_RTY_COARSE),                 1, 1, OP_SATURATE},\n"
        "   [D3D11_SB_OPCODE_DERIV_RTY_FINE]                   = {_(D3D11_SB_OPCODE_DERIV_RTY_FINE),                   1, 1, OP_SATURATE},\n"
        "   [D3D11_SB_OPCODE_GATHER4_C]                        = {_(D3D11_SB_OPCODE_GATHER4_C),                        1, 4, 0},\n"
        "   [D3D11_SB_OPCODE_RCP]                              = {_(D3D11_SB_OPCODE_RCP),                              1, 1, OP_SATURATE},\n"
        "   [D3D11_SB_OPCODE_F32TOF16]                         = {_(D3D11_SB_OPCODE_F32TOF16),                         1, 1, 0},\n"
        "   [D3D11_SB_OPCODE_F16TOF32]                         = {_(D3D11_SB_OPCODE_F16TOF32),                         1, 1, 0},\n"
        "   [D3D11_SB_OPCODE_UADDC]                            = {_(D3D11_SB_OPCODE_UADDC),                            2, 2, 0},\n"
        "   [D3D11_SB_OPCODE_USUBB]                            = {_(D3D11_SB_OPCODE_USUBB),                            2, 2, 0},\n"
        "   [D3D11_SB_OPCODE_COUNTBITS]                        = {_(D3D11_SB_OPCODE_COUNTBITS),                        1, 1, 0},\n"
        "   [D3D11_SB_OPCODE_FIRSTBIT_HI]                      = {_(D3D11_SB_OPCODE_FIRSTBIT_HI),                      1, 1, 0},\n"
        "   [D3D11_SB_OPCODE_FIRSTBIT_LO]                      = {_(D3D11_SB_OPCODE_FIRSTBIT_LO),                      1, 1, 0},\n"
        "   [D3D11_SB_OPCODE_FIRSTBIT_SHI]                     = {_(D3D11_SB_OPCODE_FIRSTBIT_SHI),                     1, 1, 0},\n"
        "   [D3D11_SB_OPCODE_UBFE]                             = {_(D3D11_SB_OPCODE_UBFE),                             1, 3, 0},\n"
        "   [D3D11_SB_OPCODE_IBFE]                             = {_(D3D11_SB_OPCODE_IBFE),                             1, 3, 0},\n"
        "   [D3D11_SB_OPCODE_BFI]                              = {_(D3D11_SB_OPCODE_BFI),                              1, 4, 0},\n"
        "   [D3D11_SB_OPCODE_BFREV]                            = {_(D3D11_SB_OPCODE_BFREV),                            1, 1, 0},\n"
        "   [D3D11_SB_OPCODE_SWAPC]                            = {_(D3D11_SB_OPCODE_SWAPC),                            2, 3, 0},\n"
        "   [D3D11_SB_OPCODE_DCL_STREAM]                       = {_(D3D11_SB_OPCODE_DCL_STREAM),                       0, 1, OP_DCL},\n"
        "   [D3D11_SB_OPCODE_DCL_GS_INSTANCE_COUNT]            = {_(D3D11_SB_OPCODE_DCL_GS_INSTANCE_COUNT),            0, 0, OP_DCL},\n"
        "   [D3D11_SB_OPCODE_EVAL_SNAPPED]                     = {_(D3D11_SB_OPCODE_EVAL_SNAPPED),                     1, 2, 0},\n"
        "   [D3D11_SB_OPCODE_EVAL_SAMPLE_INDEX]                = {_(D3D11_SB_OPCODE_EVAL_SAMPLE_INDEX),                1, 2, 0},\n"
        "   [D3D11_SB_OPCODE_EVAL_CENTROID]                    = {_(D3D11_SB_OPCODE_EVAL_CENTROID),                    1, 1, 0},\n"
        "   [D3D11_SB_OPCODE_BUFINFO]                          = {_(D3D11_SB_OPCODE_BUFINFO),                          0, 0, OP_NOT_DONE},\n"
        "   [D3D11_SB_OPCODE_DCL_RESOURCE_RAW]                 = {_(D3D11_SB_OPCODE_DCL_RESOURCE_RAW),                 0, 0, OP_NOT_DONE},\n"
        "   [D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED]          = {_(D3D11_SB_OPCODE_DCL_RESOURCE_STRUCTURED),          0, 0, OP_NOT_DONE},\n"
        "};",
        "ShaderParse SM4.1/SM5.0 opcode_info entries",
    )
    replace_once(
        sp_c,
        "   if (opcode_is_extended) {\n"
        "      /* NOTE: DECODE_IS_D3D10_SB_OPCODE_DOUBLE_EXTENDED is broken.\n"
        "       */\n"
        "      assert(!((*curr & D3D10_SB_OPERAND_DOUBLE_EXTENDED_MASK) >> D3D10_SB_OPERAND_DOUBLE_EXTENDED_SHIFT));\n"
        "\n"
        "      switch (DECODE_D3D10_SB_EXTENDED_OPCODE_TYPE(*curr)) {\n"
        "      case D3D10_SB_EXTENDED_OPCODE_EMPTY:\n"
        "         break;\n"
        "      case D3D10_SB_EXTENDED_OPCODE_SAMPLE_CONTROLS:\n"
        "         opcode->imm_texel_offset.u = DECODE_IMMEDIATE_D3D10_SB_ADDRESS_OFFSET(D3D10_SB_IMMEDIATE_ADDRESS_OFFSET_U, *curr);\n"
        "         opcode->imm_texel_offset.v = DECODE_IMMEDIATE_D3D10_SB_ADDRESS_OFFSET(D3D10_SB_IMMEDIATE_ADDRESS_OFFSET_V, *curr);\n"
        "         opcode->imm_texel_offset.w = DECODE_IMMEDIATE_D3D10_SB_ADDRESS_OFFSET(D3D10_SB_IMMEDIATE_ADDRESS_OFFSET_W, *curr);\n"
        "         break;\n"
        "      default:\n"
        "         assert(0);\n"
        "      }\n"
        "\n"
        "      curr++;\n"
        "   }",
        "   while (opcode_is_extended) {\n"
        "      switch (DECODE_D3D10_SB_EXTENDED_OPCODE_TYPE(*curr)) {\n"
        "      case D3D10_SB_EXTENDED_OPCODE_EMPTY:\n"
        "         break;\n"
        "      case D3D10_SB_EXTENDED_OPCODE_SAMPLE_CONTROLS:\n"
        "         opcode->imm_texel_offset.u = DECODE_IMMEDIATE_D3D10_SB_ADDRESS_OFFSET(D3D10_SB_IMMEDIATE_ADDRESS_OFFSET_U, *curr);\n"
        "         opcode->imm_texel_offset.v = DECODE_IMMEDIATE_D3D10_SB_ADDRESS_OFFSET(D3D10_SB_IMMEDIATE_ADDRESS_OFFSET_V, *curr);\n"
        "         opcode->imm_texel_offset.w = DECODE_IMMEDIATE_D3D10_SB_ADDRESS_OFFSET(D3D10_SB_IMMEDIATE_ADDRESS_OFFSET_W, *curr);\n"
        "         break;\n"
        "      case D3D11_SB_EXTENDED_OPCODE_RESOURCE_DIM:\n"
        "      case D3D11_SB_EXTENDED_OPCODE_RESOURCE_RETURN_TYPE:\n"
        "         break;\n"
        "      default:\n"
        "         break;\n"
        "      }\n"
        "      opcode_is_extended = DECODE_IS_D3D10_SB_OPCODE_EXTENDED(*curr);\n"
        "      curr++;\n"
        "   }",
        "ShaderParse chained SM5.0 extended opcodes",
    )
    replace_once(
        sp_c,
        "   case D3D10_SB_OPCODE_DCL_INDEX_RANGE:\n      opcode->specific.index_range_count = *curr++;\n      break;",
        "   case D3D10_SB_OPCODE_DCL_INDEX_RANGE:\n      opcode->specific.index_range_count = *curr++;\n      break;\n"
        "   case D3D11_SB_OPCODE_DCL_GS_INSTANCE_COUNT:\n      curr++;\n      break;",
        "ShaderParse DCL_GS_INSTANCE_COUNT trailing dword",
    )

    # 8. ShaderTGSI.c: SM 4.1 + SM 5.0 opcode_xlate + expansion handlers
    st_c = umd / "ShaderTGSI.c"
    replace_once(
        st_c,
        "   {D3D10_1_SB_OPCODE_LOD,                            OF_FLOAT, TGSI_LOG_UNSUPPORTED},\n"
        "   {D3D10_1_SB_OPCODE_GATHER4,                        OF_FLOAT, TGSI_LOG_UNSUPPORTED},\n"
        "   {D3D10_1_SB_OPCODE_SAMPLE_POS,                     OF_FLOAT, TGSI_LOG_UNSUPPORTED},\n"
        "   {D3D10_1_SB_OPCODE_SAMPLE_INFO,                    OF_FLOAT, TGSI_LOG_UNSUPPORTED}\n"
        "};",
        "   [D3D10_1_SB_OPCODE_LOD]                            = {D3D10_1_SB_OPCODE_LOD,                            OF_FLOAT, TGSI_EXPAND},\n"
        "   [D3D10_1_SB_OPCODE_GATHER4]                        = {D3D10_1_SB_OPCODE_GATHER4,                        OF_FLOAT, TGSI_EXPAND},\n"
        "   [D3D10_1_SB_OPCODE_SAMPLE_POS]                     = {D3D10_1_SB_OPCODE_SAMPLE_POS,                     OF_FLOAT, TGSI_EXPAND},\n"
        "   [D3D10_1_SB_OPCODE_SAMPLE_INFO]                    = {D3D10_1_SB_OPCODE_SAMPLE_INFO,                    OF_UINT,  TGSI_EXPAND},\n"
        "   [D3D11_SB_OPCODE_DERIV_RTX_COARSE]                 = {D3D11_SB_OPCODE_DERIV_RTX_COARSE,                 OF_FLOAT, TGSI_OPCODE_DDX},\n"
        "   [D3D11_SB_OPCODE_DERIV_RTX_FINE]                   = {D3D11_SB_OPCODE_DERIV_RTX_FINE,                   OF_FLOAT, TGSI_OPCODE_DDX_FINE},\n"
        "   [D3D11_SB_OPCODE_DERIV_RTY_COARSE]                 = {D3D11_SB_OPCODE_DERIV_RTY_COARSE,                 OF_FLOAT, TGSI_OPCODE_DDY},\n"
        "   [D3D11_SB_OPCODE_DERIV_RTY_FINE]                   = {D3D11_SB_OPCODE_DERIV_RTY_FINE,                   OF_FLOAT, TGSI_OPCODE_DDY_FINE},\n"
        "   [D3D11_SB_OPCODE_GATHER4_C]                        = {D3D11_SB_OPCODE_GATHER4_C,                        OF_FLOAT, TGSI_EXPAND},\n"
        "   [D3D11_SB_OPCODE_RCP]                              = {D3D11_SB_OPCODE_RCP,                              OF_FLOAT, TGSI_EXPAND},\n"
        "   [D3D11_SB_OPCODE_F32TOF16]                         = {D3D11_SB_OPCODE_F32TOF16,                         OF_FLOAT, TGSI_EXPAND},\n"
        "   [D3D11_SB_OPCODE_F16TOF32]                         = {D3D11_SB_OPCODE_F16TOF32,                         OF_UINT,  TGSI_EXPAND},\n"
        "   [D3D11_SB_OPCODE_UADDC]                            = {D3D11_SB_OPCODE_UADDC,                            OF_UINT,  TGSI_EXPAND},\n"
        "   [D3D11_SB_OPCODE_USUBB]                            = {D3D11_SB_OPCODE_USUBB,                            OF_UINT,  TGSI_EXPAND},\n"
        "   [D3D11_SB_OPCODE_COUNTBITS]                        = {D3D11_SB_OPCODE_COUNTBITS,                        OF_UINT,  TGSI_OPCODE_POPC},\n"
        "   [D3D11_SB_OPCODE_FIRSTBIT_HI]                      = {D3D11_SB_OPCODE_FIRSTBIT_HI,                      OF_UINT,  TGSI_OPCODE_UMSB},\n"
        "   [D3D11_SB_OPCODE_FIRSTBIT_LO]                      = {D3D11_SB_OPCODE_FIRSTBIT_LO,                      OF_UINT,  TGSI_OPCODE_LSB},\n"
        "   [D3D11_SB_OPCODE_FIRSTBIT_SHI]                     = {D3D11_SB_OPCODE_FIRSTBIT_SHI,                     OF_INT,   TGSI_OPCODE_IMSB},\n"
        "   [D3D11_SB_OPCODE_UBFE]                             = {D3D11_SB_OPCODE_UBFE,                             OF_UINT,  TGSI_EXPAND},\n"
        "   [D3D11_SB_OPCODE_IBFE]                             = {D3D11_SB_OPCODE_IBFE,                             OF_INT,   TGSI_EXPAND},\n"
        "   [D3D11_SB_OPCODE_BFI]                              = {D3D11_SB_OPCODE_BFI,                              OF_UINT,  TGSI_EXPAND},\n"
        "   [D3D11_SB_OPCODE_BFREV]                            = {D3D11_SB_OPCODE_BFREV,                            OF_UINT,  TGSI_OPCODE_BREV},\n"
        "   [D3D11_SB_OPCODE_SWAPC]                            = {D3D11_SB_OPCODE_SWAPC,                            OF_UINT,  TGSI_EXPAND},\n"
        "   [D3D11_SB_OPCODE_DCL_STREAM]                       = {D3D11_SB_OPCODE_DCL_STREAM,                       OF_FLOAT, TGSI_EXPAND},\n"
        "   [D3D11_SB_OPCODE_DCL_GS_INSTANCE_COUNT]            = {D3D11_SB_OPCODE_DCL_GS_INSTANCE_COUNT,            OF_FLOAT, TGSI_EXPAND},\n"
        "   [D3D11_SB_OPCODE_EVAL_SNAPPED]                     = {D3D11_SB_OPCODE_EVAL_SNAPPED,                     OF_FLOAT, TGSI_EXPAND},\n"
        "   [D3D11_SB_OPCODE_EVAL_SAMPLE_INDEX]                = {D3D11_SB_OPCODE_EVAL_SAMPLE_INDEX,                OF_FLOAT, TGSI_EXPAND},\n"
        "   [D3D11_SB_OPCODE_EVAL_CENTROID]                    = {D3D11_SB_OPCODE_EVAL_CENTROID,                    OF_FLOAT, TGSI_EXPAND},\n"
        "};",
        "ShaderTGSI SM4.1/SM5.0 opcode_xlate entries",
    )
    replace_once(
        st_c,
        "      case D3D10_SB_OPCODE_RSQ:\n         expand_unary_to_scalarf(ureg, ureg_RSQ, &sx, &opcode);\n         break;",
        "      case D3D10_SB_OPCODE_RSQ:\n         expand_unary_to_scalarf(ureg, ureg_RSQ, &sx, &opcode);\n         break;\n"
        "      case D3D11_SB_OPCODE_RCP:\n         expand_unary_to_scalarf(ureg, ureg_RCP, &sx, &opcode);\n         break;\n"
        "      case D3D11_SB_OPCODE_UBFE:\n"
        "         /* D3D11 (width, offset, value) -> TGSI (value, offset, width) */\n"
        "         ureg_UBFE(ureg, translate_dst_operand(&sx, &opcode.dst[0], opcode.saturate),\n"
        "                   translate_src_operand(&sx, &opcode.src[2], OF_UINT),\n"
        "                   translate_src_operand(&sx, &opcode.src[1], OF_UINT),\n"
        "                   translate_src_operand(&sx, &opcode.src[0], OF_UINT));\n"
        "         break;\n"
        "      case D3D11_SB_OPCODE_IBFE:\n"
        "         ureg_IBFE(ureg, translate_dst_operand(&sx, &opcode.dst[0], opcode.saturate),\n"
        "                   translate_src_operand(&sx, &opcode.src[2], OF_INT),\n"
        "                   translate_src_operand(&sx, &opcode.src[1], OF_UINT),\n"
        "                   translate_src_operand(&sx, &opcode.src[0], OF_UINT));\n"
        "         break;\n"
        "      case D3D11_SB_OPCODE_BFI:\n"
        "         /* D3D11 (width, offset, insert, base) -> TGSI (base, insert, offset, width) */\n"
        "         ureg_BFI(ureg, translate_dst_operand(&sx, &opcode.dst[0], opcode.saturate),\n"
        "                  translate_src_operand(&sx, &opcode.src[3], OF_UINT),\n"
        "                  translate_src_operand(&sx, &opcode.src[2], OF_UINT),\n"
        "                  translate_src_operand(&sx, &opcode.src[1], OF_UINT),\n"
        "                  translate_src_operand(&sx, &opcode.src[0], OF_UINT));\n"
        "         break;\n"
        "      case D3D11_SB_OPCODE_F32TOF16: {\n"
        "         struct ureg_dst dst = translate_dst_operand(&sx, &opcode.dst[0], 0);\n"
        "         struct ureg_src src = translate_src_operand(&sx, &opcode.src[0], OF_FLOAT);\n"
        "         struct ureg_dst tmp = ureg_DECL_temporary(ureg);\n"
        "         for (unsigned ch = 0; ch < 4; ch++) {\n"
        "            if (dst.WriteMask & (1u << ch)) {\n"
        "               ureg_PK2H(ureg, ureg_writemask(tmp, TGSI_WRITEMASK_X), ureg_scalar(src, ch));\n"
        "               ureg_AND(ureg, ureg_writemask(dst, 1u << ch), ureg_scalar(ureg_src(tmp), TGSI_SWIZZLE_X), ureg_imm1u(ureg, 0xFFFFu));\n"
        "            }\n"
        "         }\n"
        "         ureg_release_temporary(ureg, tmp);\n"
        "         break;\n"
        "      }\n"
        "      case D3D11_SB_OPCODE_F16TOF32: {\n"
        "         struct ureg_dst dst = translate_dst_operand(&sx, &opcode.dst[0], 0);\n"
        "         struct ureg_src src = translate_src_operand(&sx, &opcode.src[0], OF_UINT);\n"
        "         struct ureg_dst tmp = ureg_DECL_temporary(ureg);\n"
        "         for (unsigned ch = 0; ch < 4; ch++) {\n"
        "            if (dst.WriteMask & (1u << ch)) {\n"
        "               ureg_UP2H(ureg, ureg_writemask(tmp, TGSI_WRITEMASK_XY), ureg_scalar(src, ch));\n"
        "               ureg_MOV(ureg, ureg_writemask(dst, 1u << ch), ureg_scalar(ureg_src(tmp), TGSI_SWIZZLE_X));\n"
        "            }\n"
        "         }\n"
        "         ureg_release_temporary(ureg, tmp);\n"
        "         break;\n"
        "      }\n"
        "      case D3D11_SB_OPCODE_UADDC: {\n"
        "         struct ureg_src a = translate_src_operand(&sx, &opcode.src[0], OF_UINT);\n"
        "         struct ureg_src b = translate_src_operand(&sx, &opcode.src[1], OF_UINT);\n"
        "         struct ureg_dst sum = ureg_DECL_temporary(ureg);\n"
        "         ureg_UADD(ureg, sum, a, b);\n"
        "         if (opcode.dst[0].base.type != D3D10_SB_OPERAND_TYPE_NULL)\n"
        "            ureg_MOV(ureg, translate_dst_operand(&sx, &opcode.dst[0], 0), ureg_src(sum));\n"
        "         if (opcode.dst[1].base.type != D3D10_SB_OPERAND_TYPE_NULL) {\n"
        "            struct ureg_dst c = ureg_DECL_temporary(ureg);\n"
        "            ureg_USLT(ureg, c, ureg_src(sum), a);\n"
        "            ureg_AND(ureg, translate_dst_operand(&sx, &opcode.dst[1], 0), ureg_src(c), ureg_imm1u(ureg, 1u));\n"
        "            ureg_release_temporary(ureg, c);\n"
        "         }\n"
        "         ureg_release_temporary(ureg, sum);\n"
        "         break;\n"
        "      }\n"
        "      case D3D11_SB_OPCODE_USUBB: {\n"
        "         struct ureg_src a = translate_src_operand(&sx, &opcode.src[0], OF_UINT);\n"
        "         struct ureg_src b = translate_src_operand(&sx, &opcode.src[1], OF_UINT);\n"
        "         struct ureg_dst negb = ureg_DECL_temporary(ureg);\n"
        "         ureg_INEG(ureg, negb, b);\n"
        "         if (opcode.dst[0].base.type != D3D10_SB_OPERAND_TYPE_NULL)\n"
        "            ureg_UADD(ureg, translate_dst_operand(&sx, &opcode.dst[0], 0), a, ureg_src(negb));\n"
        "         if (opcode.dst[1].base.type != D3D10_SB_OPERAND_TYPE_NULL) {\n"
        "            struct ureg_dst brw = ureg_DECL_temporary(ureg);\n"
        "            ureg_USLT(ureg, brw, a, b);\n"
        "            ureg_AND(ureg, translate_dst_operand(&sx, &opcode.dst[1], 0), ureg_src(brw), ureg_imm1u(ureg, 1u));\n"
        "            ureg_release_temporary(ureg, brw);\n"
        "         }\n"
        "         ureg_release_temporary(ureg, negb);\n"
        "         break;\n"
        "      }\n"
        "      case D3D11_SB_OPCODE_SWAPC: {\n"
        "         struct ureg_src cond = translate_src_operand(&sx, &opcode.src[0], OF_UINT);\n"
        "         struct ureg_src s1 = translate_src_operand(&sx, &opcode.src[1], OF_UINT);\n"
        "         struct ureg_src s2 = translate_src_operand(&sx, &opcode.src[2], OF_UINT);\n"
        "         if (opcode.dst[0].base.type != D3D10_SB_OPERAND_TYPE_NULL)\n"
        "            ureg_UCMP(ureg, translate_dst_operand(&sx, &opcode.dst[0], 0), cond, s2, s1);\n"
        "         if (opcode.dst[1].base.type != D3D10_SB_OPERAND_TYPE_NULL)\n"
        "            ureg_UCMP(ureg, translate_dst_operand(&sx, &opcode.dst[1], 0), cond, s1, s2);\n"
        "         break;\n"
        "      }\n"
        "      case D3D10_1_SB_OPCODE_GATHER4: {\n"
        "         struct ureg_src srcreg[3];\n"
        "         srcreg[0] = translate_src_operand(&sx, &opcode.src[0], OF_FLOAT);\n"
        "         srcreg[1] = translate_src_operand(&sx, &opcode.src[1], OF_UINT);\n"
        "         srcreg[2] = translate_src_operand(&sx, &opcode.src[2], OF_UINT);\n"
        "         sample_ureg_emit(ureg, TGSI_OPCODE_GATHER4, 3, &opcode,\n"
        "                          translate_dst_operand(&sx, &opcode.dst[0], 0), srcreg);\n"
        "         break;\n"
        "      }\n"
        "      case D3D11_SB_OPCODE_GATHER4_C: {\n"
        "         struct ureg_src srcreg[4];\n"
        "         srcreg[0] = translate_src_operand(&sx, &opcode.src[0], OF_FLOAT);\n"
        "         srcreg[1] = translate_src_operand(&sx, &opcode.src[1], OF_UINT);\n"
        "         srcreg[2] = translate_src_operand(&sx, &opcode.src[2], OF_UINT);\n"
        "         srcreg[3] = translate_src_operand(&sx, &opcode.src[3], OF_FLOAT);\n"
        "         sample_ureg_emit(ureg, TGSI_OPCODE_GATHER4, 4, &opcode,\n"
        "                          translate_dst_operand(&sx, &opcode.dst[0], 0), srcreg);\n"
        "         break;\n"
        "      }\n"
        "      case D3D10_1_SB_OPCODE_LOD: {\n"
        "         struct ureg_src srcreg[3];\n"
        "         srcreg[0] = translate_src_operand(&sx, &opcode.src[0], OF_FLOAT);\n"
        "         srcreg[1] = translate_src_operand(&sx, &opcode.src[1], OF_UINT);\n"
        "         srcreg[2] = translate_src_operand(&sx, &opcode.src[2], OF_UINT);\n"
        "         sample_ureg_emit(ureg, TGSI_OPCODE_LOD, 3, &opcode,\n"
        "                          translate_dst_operand(&sx, &opcode.dst[0], 0), srcreg);\n"
        "         break;\n"
        "      }\n"
        "      case D3D10_1_SB_OPCODE_SAMPLE_POS:\n"
        "         ureg_MOV(ureg, translate_dst_operand(&sx, &opcode.dst[0], 0), ureg_imm4f(ureg, 0.0f, 0.0f, 0.0f, 0.0f));\n"
        "         break;\n"
        "      case D3D10_1_SB_OPCODE_SAMPLE_INFO:\n"
        "         ureg_MOV(ureg, translate_dst_operand(&sx, &opcode.dst[0], 0), ureg_imm4u(ureg, 1u, 1u, 1u, 1u));\n"
        "         break;\n"
        "      case D3D11_SB_OPCODE_EVAL_SNAPPED:\n"
        "      case D3D11_SB_OPCODE_EVAL_SAMPLE_INDEX:\n"
        "      case D3D11_SB_OPCODE_EVAL_CENTROID:\n"
        "         ureg_MOV(ureg, translate_dst_operand(&sx, &opcode.dst[0], 0),\n"
        "                  translate_src_operand(&sx, &opcode.src[0], OF_FLOAT));\n"
        "         break;",
        "ShaderTGSI SM4.1/SM5.0 instruction expansions",
    )
    replace_once(
        st_c,
        "      case D3D10_SB_OPCODE_DCL_INDEX_RANGE:\n      case D3D10_SB_OPCODE_DCL_GLOBAL_FLAGS:",
        "      case D3D10_SB_OPCODE_DCL_INDEX_RANGE:\n      case D3D10_SB_OPCODE_DCL_GLOBAL_FLAGS:\n      case D3D11_SB_OPCODE_DCL_STREAM:\n      case D3D11_SB_OPCODE_DCL_GS_INSTANCE_COUNT:",
        "ShaderTGSI ignore DCL_STREAM / DCL_GS_INSTANCE_COUNT",
    )

    # 9. meson.build: add TopazD3d11_1.cpp and TopazD3d11Video.cpp
    meson_build = umd / "meson.build"
    replace_once(
        meson_build,
        "    'topaz_wddm.cpp'",
        "    'topaz_wddm.cpp',\n    'TopazD3d11_1.cpp',\n    'TopazD3d11Video.cpp'",
        "add TopazD3d11_1.cpp + TopazD3d11Video.cpp to meson.build",
    )

    # 10. Edge/ANGLE/Skia GaneshGL sampleCounts fix (State.h, Device.cpp):
    #     - Enable SUPPORT_MSAA 1 so CheckFormatSupport sets MULTISAMPLE_RENDERTARGET for RT/DS
    #       formats -> ANGLE renderer11_utils.cpp inserts 1x into textureCaps.sampleCounts so
    #       Skia GrGLCaps::getRenderTargetSampleCount(1) succeeds (fixes skia_output_surface_impl:1218).
    #     - CheckMultisampleQualityLevels returns 1 for SampleCount==1 and 0 for SampleCount>1
    #       so dwmcore.dll / Direct2D stays on 1x non-MSAA surfaces (never hits unimplemented MSAA).
    state_h = umd / "State.h"
    replace_once(
        state_h,
        "#define SUPPORT_MSAA 0",
        "#define SUPPORT_MSAA 1",
        "State.h enable SUPPORT_MSAA for ANGLE/Skia",
    )
    replace_once(
        device_cpp,
        "   /* XXX: Disable MSAA */\n   *pNumQualityLevels = 0;",
        "   struct pipe_context *pipe = CastPipeContext(hDevice);\n"
        "   struct pipe_screen *screen = pipe ? pipe->screen : NULL;\n"
        "   enum pipe_format fmt = FormatTranslate(Format, false);\n"
        "   if (screen && fmt != PIPE_FORMAT_NONE && SampleCount == 1) {\n"
        "      *pNumQualityLevels = 1;\n"
        "      return;\n"
        "   }\n"
        "   *pNumQualityLevels = 0;",
        "Device.cpp CheckMultisampleQualityLevels 1x-only (DWM-safe + ANGLE/Skia)",
    )
    replace_once(
        device_cpp,
        "   if (screen->is_format_supported(screen, format, PIPE_TEXTURE_2D, 0, 0,\n"
        "                                   PIPE_BIND_RENDER_TARGET)) {",
        "   /* SRV-only depth/stencil views translate to PIPE_FORMAT_Z24/Z32, which Freedreno marks\n"
        "    * as color+depth renderable (_TC). Windows 11 d3d11.dll D3D11CreateDevice strictly checks\n"
        "    * every typeless family (0x18004040c -> 0x1800413b4) and immediately aborts with\n"
        "    * DXGI_ERROR_DRIVER_INTERNAL_ERROR (0x887A0020) if any of these 4 formats reports\n"
        "    * D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET (0x8). */\n"
        "   const bool isSrvOnlyDepth =\n"
        "      (Format == DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS ||\n"
        "       Format == DXGI_FORMAT_X32_TYPELESS_G8X24_UINT ||\n"
        "       Format == DXGI_FORMAT_R24_UNORM_X8_TYPELESS ||\n"
        "       Format == DXGI_FORMAT_X24_TYPELESS_G8_UINT);\n\n"
        "   if (!isSrvOnlyDepth && screen->is_format_supported(screen, format, PIPE_TEXTURE_2D, 0, 0,\n"
        "                                   PIPE_BIND_RENDER_TARGET)) {",
        "Device.cpp CheckFormatSupport exclude SRV-only depth views from RT/MSAA",
    )
    replace_once(
        device_cpp,
        "#if SUPPORT_MSAA\n      if (screen->is_format_supported(screen, format, PIPE_TEXTURE_2D, 4, 4,\n                                      PIPE_BIND_RENDER_TARGET)) {\n         *pFormatCaps |= D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_LOAD;\n      }\n#endif",
        "#if SUPPORT_MSAA\n      if (!isSrvOnlyDepth && screen->is_format_supported(screen, format, PIPE_TEXTURE_2D, 4, 4,\n                                      PIPE_BIND_RENDER_TARGET)) {\n         *pFormatCaps |= D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_LOAD;\n      }\n#endif\n   }\n   if (!isSrvOnlyDepth && screen->is_format_supported(screen, format, PIPE_TEXTURE_2D, 0, 0,\n                                   PIPE_BIND_DEPTH_STENCIL)) {\n#if SUPPORT_MSAA\n      if (screen->is_format_supported(screen, format, PIPE_TEXTURE_2D, 4, 4,\n                                      PIPE_BIND_DEPTH_STENCIL)) {\n         *pFormatCaps |= D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET;\n      }\n#endif",
        "Device.cpp CheckFormatSupport depth/stencil MSAA (excluding SRV-only depth views)",
    )

    # 11. Direct2D min10float/min16float extended operand parsing fix (ShaderParse.c)
    sp_c = umd / "ShaderParse.c"
    replace_once(
        sp_c,
        "   assert(!DECODE_IS_D3D10_SB_OPERAND_EXTENDED(**curr));\n"
        "   assert(DECODE_D3D10_SB_OPERAND_NUM_COMPONENTS(**curr) == D3D10_SB_OPERAND_4_COMPONENT);\n"
        "   assert(DECODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(**curr) == D3D10_SB_OPERAND_4_COMPONENT_SELECT_1_MODE);\n"
        "\n"
        "   operand->comp = DECODE_D3D10_SB_OPERAND_4_COMPONENT_SELECT_1(**curr);\n"
        "\n"
        "   operand->type = DECODE_D3D10_SB_OPERAND_TYPE(**curr);\n"
        "   assert(operand->type != D3D10_SB_OPERAND_TYPE_IMMEDIATE32);\n"
        "\n"
        "   /* Index dimension. */\n"
        "   assert(DECODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(0, **curr) == D3D10_SB_OPERAND_INDEX_IMMEDIATE32);\n"
        "\n"
        "   if (DECODE_D3D10_SB_OPERAND_INDEX_DIMENSION(**curr) == D3D10_SB_OPERAND_INDEX_1D) {\n"
        "      (*curr)++;\n"
        "      operand->index[0].imm = **curr;\n"
        "   } else {\n"
        "      assert(DECODE_D3D10_SB_OPERAND_INDEX_DIMENSION(**curr) == D3D10_SB_OPERAND_INDEX_2D);\n"
        "      (*curr)++;\n"
        "      operand->index[0].imm = **curr;\n"
        "      (*curr)++;\n"
        "      operand->index[1].imm = **curr;\n"
        "\n"
        "   }",
        "   unsigned op_tok = **curr;\n"
        "   bool rel_ext = DECODE_IS_D3D10_SB_OPERAND_EXTENDED(op_tok);\n"
        "   assert(DECODE_D3D10_SB_OPERAND_NUM_COMPONENTS(op_tok) == D3D10_SB_OPERAND_4_COMPONENT);\n"
        "   assert(DECODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(op_tok) == D3D10_SB_OPERAND_4_COMPONENT_SELECT_1_MODE);\n"
        "\n"
        "   operand->comp = DECODE_D3D10_SB_OPERAND_4_COMPONENT_SELECT_1(op_tok);\n"
        "\n"
        "   operand->type = DECODE_D3D10_SB_OPERAND_TYPE(op_tok);\n"
        "   assert(operand->type != D3D10_SB_OPERAND_TYPE_IMMEDIATE32);\n"
        "\n"
        "   /* Index dimension. */\n"
        "   assert(DECODE_D3D10_SB_OPERAND_INDEX_REPRESENTATION(0, op_tok) == D3D10_SB_OPERAND_INDEX_IMMEDIATE32);\n"
        "\n"
        "   while (rel_ext) {\n"
        "      (*curr)++;\n"
        "      rel_ext = !!((**curr & D3D10_SB_OPERAND_DOUBLE_EXTENDED_MASK) >> D3D10_SB_OPERAND_DOUBLE_EXTENDED_SHIFT);\n"
        "   }\n"
        "\n"
        "   if (DECODE_D3D10_SB_OPERAND_INDEX_DIMENSION(op_tok) == D3D10_SB_OPERAND_INDEX_1D) {\n"
        "      (*curr)++;\n"
        "      operand->index[0].imm = **curr;\n"
        "   } else {\n"
        "      assert(DECODE_D3D10_SB_OPERAND_INDEX_DIMENSION(op_tok) == D3D10_SB_OPERAND_INDEX_2D);\n"
        "      (*curr)++;\n"
        "      operand->index[0].imm = **curr;\n"
        "      (*curr)++;\n"
        "      operand->index[1].imm = **curr;\n"
        "   }",
        "ShaderParse parse_relative_operand extended token skip",
    )
    replace_once(
        sp_c,
        "   /* Destination operands. */\n"
        "   for (i = 0; i < info->num_dst; i++) {\n"
        "      D3D10_SB_OPERAND_NUM_COMPONENTS num_components;\n"
        "\n"
        "      assert(!DECODE_IS_D3D10_SB_OPERAND_EXTENDED(*curr));\n"
        "\n"
        "      num_components = DECODE_D3D10_SB_OPERAND_NUM_COMPONENTS(*curr);\n"
        "      if (num_components == D3D10_SB_OPERAND_4_COMPONENT) {\n"
        "         D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE selection_mode;\n"
        "\n"
        "         selection_mode = DECODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(*curr);\n"
        "         assert(selection_mode == D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE);\n"
        "\n"
        "         opcode->dst[i].mask = DECODE_D3D10_SB_OPERAND_4_COMPONENT_MASK(*curr);\n"
        "      } else {\n"
        "         assert(num_components == D3D10_SB_OPERAND_0_COMPONENT ||\n"
        "                num_components == D3D10_SB_OPERAND_1_COMPONENT);\n"
        "\n"
        "         opcode->dst[i].mask = D3D10_SB_OPERAND_4_COMPONENT_MASK_X;\n"
        "      }\n"
        "\n"
        "      parse_operand(&curr, &opcode->dst[i].base);\n"
        "      parse_operand_index(&curr, &opcode->dst[i].base);\n"
        "   }",
        "   /* Destination operands. */\n"
        "   for (i = 0; i < info->num_dst; i++) {\n"
        "      bool dst_ext = DECODE_IS_D3D10_SB_OPERAND_EXTENDED(*curr);\n"
        "      D3D10_SB_OPERAND_NUM_COMPONENTS num_components;\n"
        "\n"
        "      num_components = DECODE_D3D10_SB_OPERAND_NUM_COMPONENTS(*curr);\n"
        "      if (num_components == D3D10_SB_OPERAND_4_COMPONENT) {\n"
        "         D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE selection_mode;\n"
        "\n"
        "         selection_mode = DECODE_D3D10_SB_OPERAND_4_COMPONENT_SELECTION_MODE(*curr);\n"
        "         assert(selection_mode == D3D10_SB_OPERAND_4_COMPONENT_MASK_MODE);\n"
        "\n"
        "         opcode->dst[i].mask = DECODE_D3D10_SB_OPERAND_4_COMPONENT_MASK(*curr);\n"
        "      } else {\n"
        "         assert(num_components == D3D10_SB_OPERAND_0_COMPONENT ||\n"
        "                num_components == D3D10_SB_OPERAND_1_COMPONENT);\n"
        "\n"
        "         opcode->dst[i].mask = D3D10_SB_OPERAND_4_COMPONENT_MASK_X;\n"
        "      }\n"
        "\n"
        "      parse_operand(&curr, &opcode->dst[i].base);\n"
        "      while (dst_ext) {\n"
        "         dst_ext = !!((*curr & D3D10_SB_OPERAND_DOUBLE_EXTENDED_MASK) >> D3D10_SB_OPERAND_DOUBLE_EXTENDED_SHIFT);\n"
        "         curr++;\n"
        "      }\n"
        "      parse_operand_index(&curr, &opcode->dst[i].base);\n"
        "   }",
        "ShaderParse dst extended operand token skip (Direct2D min10float/min16float)",
    )
    replace_once(
        sp_c,
        "      if (extended) {\n"
        "         /* NOTE: DECODE_IS_D3D10_SB_OPERAND_DOUBLE_EXTENDED is broken.\n"
        "          */\n"
        "         assert(!((*curr & D3D10_SB_OPERAND_DOUBLE_EXTENDED_MASK) >> D3D10_SB_OPERAND_DOUBLE_EXTENDED_SHIFT));\n"
        "\n"
        "         switch (DECODE_D3D10_SB_EXTENDED_OPERAND_TYPE(*curr)) {\n"
        "         case D3D10_SB_EXTENDED_OPERAND_EMPTY:\n"
        "            break;\n"
        "\n"
        "         case D3D10_SB_EXTENDED_OPERAND_MODIFIER:\n"
        "            opcode->src[i].modifier = DECODE_D3D10_SB_OPERAND_MODIFIER(*curr);\n"
        "            break;\n"
        "\n"
        "         default:\n"
        "            assert(0);\n"
        "         }\n"
        "\n"
        "         curr++;\n"
        "      }",
        "      while (extended) {\n"
        "         bool next_ext = !!((*curr & D3D10_SB_OPERAND_DOUBLE_EXTENDED_MASK) >> D3D10_SB_OPERAND_DOUBLE_EXTENDED_SHIFT);\n"
        "         switch (DECODE_D3D10_SB_EXTENDED_OPERAND_TYPE(*curr)) {\n"
        "         case D3D10_SB_EXTENDED_OPERAND_EMPTY:\n"
        "            break;\n"
        "\n"
        "         case D3D10_SB_EXTENDED_OPERAND_MODIFIER:\n"
        "            opcode->src[i].modifier = DECODE_D3D10_SB_OPERAND_MODIFIER(*curr);\n"
        "            break;\n"
        "\n"
        "         default:\n"
        "            break;\n"
        "         }\n"
        "         curr++;\n"
        "         extended = next_ext;\n"
        "      }",
        "ShaderParse src chained extended operand skip",
    )

    # 12. tgsi_to_nir.c nested RET lowering + Shader.cpp is_uv_plane init + freedreno dual_color_blend_by_location
    ttn_c = root / "src/gallium/auxiliary/nir/tgsi_to_nir.c"
    replace_once(
        ttn_c,
        "      if (nir_cursor_current_block(b->cursor)->cf_node.parent != &b->impl->cf_node)\n"
        "         fprintf(stderr, \"tgsi_to_nir: nested RET ignored\\n\");",
        "      if (nir_cursor_current_block(b->cursor)->cf_node.parent != &b->impl->cf_node)\n"
        "         nir_jump(b, nir_jump_return);",
        "tgsi_to_nir emit real nir_jump_return for nested RET",
    )
    replace_once(
        ttn_c,
        "   ttn_parse_tgsi(c, tgsi_tokens);\n   ttn_add_output_stores(c);",
        "   ttn_parse_tgsi(c, tgsi_tokens);\n   nir_lower_returns(c->build.shader);\n   c->build.cursor = nir_after_impl(c->build.impl);\n   if (c->build.shader->info.stage != MESA_SHADER_GEOMETRY)\n      ttn_add_output_stores(c);",
        "tgsi_to_nir lower returns before output stores (skip trailing store for GS)",
    )
    shader_cpp = umd / "Shader.cpp"
    replace_once(
        shader_cpp,
        "   \n   pSRView->resource = CastResource(pCreateSRView->hDrvResource);\n\n   struct pipe_sampler_view desc;",
        "   \n   pSRView->resource = CastResource(pCreateSRView->hDrvResource);\n   pSRView->is_uv_plane = false;\n\n   struct pipe_sampler_view desc;",
        "Shader.cpp initialize is_uv_plane in CreateShaderResourceView",
    )
    replace_once(
        shader_cpp,
        "\n   pSRView->resource = CastResource(pCreateSRView->hDrvResource);\n\n   struct pipe_sampler_view desc;",
        "\n   pSRView->resource = CastResource(pCreateSRView->hDrvResource);\n   pSRView->is_uv_plane = false;\n\n   struct pipe_sampler_view desc;",
        "Shader.cpp initialize is_uv_plane in CreateShaderResourceView1",
    )
    fd_screen_c = root / "src/gallium/drivers/freedreno/freedreno_screen.c"
    replace_once(
        fd_screen_c,
        "   screen->driconf.dual_color_blend_by_location =\n         driQueryOptionb(config->options, \"dual_color_blend_by_location\");",
        "   screen->driconf.dual_color_blend_by_location =\n         driQueryOptionb(config->options, \"dual_color_blend_by_location\");\n#ifdef _WIN32\n   screen->driconf.dual_color_blend_by_location = true;\n#endif",
        "freedreno_screen enable dual_color_blend_by_location on Windows",
    )

    # 13. Resource.cpp OpenResource: NEVER pass tmpl=NULL to freedreno fd_resource_from_handle
    #     (crashes inside alloc_resource_struct at [NULL + 0x40] in Explorer.EXE / WinUI3 / Edge).
    resource_cpp = umd / "Resource.cpp"
    replace_once(
        resource_cpp,
        "   /* TopazGpu C2: the allocation's private data names the BO */\n"
        "   pResource->resource = TopazWddmOpen(pDevice, pOpenResource, &pResource->hAllocation);\n"
        "   if (!pResource->resource)\n"
        "   pResource->resource =\n"
        "      pDevice->screen->resource_from_handle(pDevice->screen, NULL, &whandle, 0);",
        "   /* TopazGpu C2: import shared BO via TopazWddmOpen; never pass NULL tmpl to freedreno */\n"
        "   pResource->resource = TopazWddmOpen(pDevice, pOpenResource, &pResource->hAllocation);",
        "Resource.cpp OpenResource remove NULL tmpl fallback crash",
    )

    # 14. Fix WindowsTerminal.exe / LogonUI.exe / Direct2D crash at add_defs_uses (d3d10umd.dll+0x1954a0):
    #     - Direct2D / WinUI3 / AtlasEngine shaders use DXBC SWITCH/CASE/DEFAULT/ENDSWITCH.
    #     - Previously ShaderTGSI emitted raw TGSI_OPCODE_SWITCH/CASE/DEFAULT/ENDSWITCH (NumDstRegs==0),
    #       which hit tgsi_to_nir.c default:, set dst = nir_imm_vec4(0), and called
    #       nir_build_store_reg(b, dst, reg=NULL) -> crash in add_defs_uses [NULL+0x8]!
    #     - Fix all three layers:
    #       (a) Lower DXBC SWITCH/CASE/DEFAULT/ENDSWITCH in ShaderTGSI.c into BGNLOOP+UIF+BRK+ENDLOOP
    #           (semantically exact, including fall-through and break).
    #       (b) Guard unmapped SM5.0 opcodes/operands in ShaderParse.c + ShaderTGSI.c (never emit bogus ARL).
    #       (c) In tgsi_to_nir.c: guard NumDstRegs>0 in default:, guard !reg before store_reg,
    #           guard NULL temp/imm/addr/input/output regs, and implement PK2H/UP2H/GATHER4/LOD.
    replace_once(
        sp_c,
        "   if (info->flags & OP_NOT_DONE) {",
        "   if (!info->name || (info->flags & OP_NOT_DONE)) {",
        "ShaderParse skip unmapped SM5.0 opcodes cleanly by length",
    )
    replace_once(
        st_c,
        "   {D3D10_SB_OPCODE_CASE,                             OF_UINT,  TGSI_OPCODE_CASE},",
        "   {D3D10_SB_OPCODE_CASE,                             OF_UINT,  TGSI_EXPAND},",
        "ShaderTGSI expand CASE",
    )
    replace_once(
        st_c,
        "   {D3D10_SB_OPCODE_DEFAULT,                          OF_FLOAT, TGSI_OPCODE_DEFAULT},",
        "   {D3D10_SB_OPCODE_DEFAULT,                          OF_FLOAT, TGSI_EXPAND},",
        "ShaderTGSI expand DEFAULT",
    )
    replace_once(
        st_c,
        "   {D3D10_SB_OPCODE_ENDSWITCH,                        OF_FLOAT, TGSI_OPCODE_ENDSWITCH},",
        "   {D3D10_SB_OPCODE_ENDSWITCH,                        OF_FLOAT, TGSI_EXPAND},",
        "ShaderTGSI expand ENDSWITCH",
    )
    replace_once(
        st_c,
        "   {D3D10_SB_OPCODE_SWITCH,                           OF_UINT,  TGSI_OPCODE_SWITCH},",
        "   {D3D10_SB_OPCODE_SWITCH,                           OF_UINT,  TGSI_EXPAND},",
        "ShaderTGSI expand SWITCH",
    )
    replace_once(
        st_c,
        "   struct Shader_label *labels;\n   uint num_labels;\n   uint max_labels;\n};",
        "   struct Shader_label *labels;\n   uint num_labels;\n   uint max_labels;\n\n"
        "   struct {\n"
        "      struct ureg_dst sel;\n"
        "      struct ureg_dst matched;\n"
        "      struct ureg_dst any_case;\n"
        "      bool in_block;\n"
        "   } sw_stack[16];\n"
        "   uint sw_depth;\n};",
        "ShaderTGSI add switch lowering stack to Shader_xlate",
    )
    replace_once(
        st_c,
        "   case D3D10_SB_OPERAND_TYPE_OUTPUT_COVERAGE_MASK:\n"
        "      /* XXX: Translate more operands types.\n"
        "       */\n"
        "      LOG_UNSUPPORTED(true);\n"
        "      reg = ureg_DECL_temporary(sx->ureg);\n"
        "   }",
        "   case D3D10_SB_OPERAND_TYPE_OUTPUT_COVERAGE_MASK:\n"
        "   default:\n"
        "      /* XXX: Translate more operands types.\n"
        "       */\n"
        "      LOG_UNSUPPORTED(true);\n"
        "      reg = ureg_DECL_temporary(sx->ureg);\n"
        "      break;\n"
        "   }",
        "ShaderTGSI translate_operand add default case for SM5.0 operand types",
    )
    replace_once(
        st_c,
        "      case D3D10_SB_OPCODE_DCL_INDEX_RANGE:\n"
        "      case D3D10_SB_OPCODE_DCL_GLOBAL_FLAGS:\n"
        "      case D3D11_SB_OPCODE_DCL_STREAM:\n"
        "      case D3D11_SB_OPCODE_DCL_GS_INSTANCE_COUNT:\n"
        "         /* Ignore */\n"
        "         break;",
        "      case D3D10_SB_OPCODE_SWITCH: {\n"
        "         unsigned label = 0;\n"
        "         if (sx.sw_depth < 16) {\n"
        "            struct ureg_dst sel = ureg_DECL_temporary(ureg);\n"
        "            struct ureg_dst matched = ureg_DECL_temporary(ureg);\n"
        "            struct ureg_dst any_case = ureg_DECL_temporary(ureg);\n"
        "            ureg_MOV(ureg, sel, translate_src_operand(&sx, &opcode.src[0], OF_UINT));\n"
        "            ureg_MOV(ureg, matched, ureg_imm1u(ureg, 0));\n"
        "            ureg_MOV(ureg, any_case, ureg_imm1u(ureg, 0));\n"
        "            sx.sw_stack[sx.sw_depth].sel = sel;\n"
        "            sx.sw_stack[sx.sw_depth].matched = matched;\n"
        "            sx.sw_stack[sx.sw_depth].any_case = any_case;\n"
        "            sx.sw_stack[sx.sw_depth].in_block = false;\n"
        "         }\n"
        "         sx.sw_depth++;\n"
        "         ureg_BGNLOOP(ureg, &label);\n"
        "         break;\n"
        "      }\n"
        "      case D3D10_SB_OPCODE_CASE: {\n"
        "         unsigned label = 0;\n"
        "         if (sx.sw_depth > 0 && sx.sw_depth <= 16) {\n"
        "            unsigned idx = sx.sw_depth - 1;\n"
        "            struct ureg_dst tmp = ureg_DECL_temporary(ureg);\n"
        "            if (sx.sw_stack[idx].in_block) {\n"
        "               ureg_ENDIF(ureg);\n"
        "               sx.sw_stack[idx].in_block = false;\n"
        "            }\n"
        "            ureg_USEQ(ureg, tmp, ureg_src(sx.sw_stack[idx].sel),\n"
        "                      translate_src_operand(&sx, &opcode.src[0], OF_UINT));\n"
        "            ureg_OR(ureg, sx.sw_stack[idx].matched, ureg_src(sx.sw_stack[idx].matched), ureg_src(tmp));\n"
        "            ureg_OR(ureg, sx.sw_stack[idx].any_case, ureg_src(sx.sw_stack[idx].any_case), ureg_src(tmp));\n"
        "            ureg_release_temporary(ureg, tmp);\n"
        "            ureg_UIF(ureg, ureg_src(sx.sw_stack[idx].matched), &label);\n"
        "            sx.sw_stack[idx].in_block = true;\n"
        "         }\n"
        "         break;\n"
        "      }\n"
        "      case D3D10_SB_OPCODE_DEFAULT: {\n"
        "         unsigned label = 0;\n"
        "         if (sx.sw_depth > 0 && sx.sw_depth <= 16) {\n"
        "            unsigned idx = sx.sw_depth - 1;\n"
        "            struct ureg_dst tmp = ureg_DECL_temporary(ureg);\n"
        "            if (sx.sw_stack[idx].in_block) {\n"
        "               ureg_ENDIF(ureg);\n"
        "               sx.sw_stack[idx].in_block = false;\n"
        "            }\n"
        "            ureg_USEQ(ureg, tmp, ureg_src(sx.sw_stack[idx].any_case), ureg_imm1u(ureg, 0));\n"
        "            ureg_OR(ureg, sx.sw_stack[idx].matched, ureg_src(sx.sw_stack[idx].matched), ureg_src(tmp));\n"
        "            ureg_release_temporary(ureg, tmp);\n"
        "            ureg_UIF(ureg, ureg_src(sx.sw_stack[idx].matched), &label);\n"
        "            sx.sw_stack[idx].in_block = true;\n"
        "         }\n"
        "         break;\n"
        "      }\n"
        "      case D3D10_SB_OPCODE_ENDSWITCH: {\n"
        "         unsigned label = 0;\n"
        "         if (sx.sw_depth > 0) {\n"
        "            sx.sw_depth--;\n"
        "            if (sx.sw_depth < 16) {\n"
        "               if (sx.sw_stack[sx.sw_depth].in_block) {\n"
        "                  ureg_ENDIF(ureg);\n"
        "                  sx.sw_stack[sx.sw_depth].in_block = false;\n"
        "               }\n"
        "               ureg_release_temporary(ureg, sx.sw_stack[sx.sw_depth].sel);\n"
        "               ureg_release_temporary(ureg, sx.sw_stack[sx.sw_depth].matched);\n"
        "               ureg_release_temporary(ureg, sx.sw_stack[sx.sw_depth].any_case);\n"
        "            }\n"
        "         }\n"
        "         ureg_BRK(ureg);\n"
        "         ureg_ENDLOOP(ureg, &label);\n"
        "         break;\n"
        "      }\n"
        "      case D3D10_SB_OPCODE_DCL_INDEX_RANGE:\n"
        "      case D3D10_SB_OPCODE_DCL_GLOBAL_FLAGS:\n"
        "      case D3D11_SB_OPCODE_DCL_STREAM:\n"
        "      case D3D11_SB_OPCODE_DCL_GS_INSTANCE_COUNT:\n"
        "         /* Ignore */\n"
        "         break;",
        "ShaderTGSI lower SWITCH/CASE/DEFAULT/ENDSWITCH to BGNLOOP+UIF+BRK+ENDLOOP",
    )
    replace_once(
        st_c,
        "            if (ox->tgsi_opcode == TGSI_LOG_UNSUPPORTED) {\n"
        "               if (!shader_dumped) {\n"
        "                  dx10_shader_dump_tokens(code);\n"
        "                  shader_dumped = true;\n"
        "               }\n"
        "               debug_printf(\"%s: unsupported opcode %i\\n\",\n"
        "                            __func__, ox->type);\n"
        "               assert(ox->tgsi_opcode != TGSI_LOG_UNSUPPORTED);\n"
        "            }",
        "            if (ox->type != opcode.type || ox->tgsi_opcode == TGSI_LOG_UNSUPPORTED ||\n"
        "                ox->tgsi_opcode == TGSI_EXPAND) {\n"
        "               debug_printf(\"%s: skipping unsupported opcode %i\\n\",\n"
        "                            __func__, opcode.type);\n"
        "               break;\n"
        "            }",
        "ShaderTGSI skip unmapped/unsupported opcodes instead of emitting bogus ARL",
    )

    # tgsi_to_nir.c: fix add_defs_uses NULL-reg crash + add PK2H/UP2H/GATHER4/LOD
    replace_once(
        ttn_c,
        "      } else {\n"
        "         assert(!indirect);\n"
        "         src = nir_src_for_ssa(nir_load_reg(b, c->temp_regs[index].reg));\n"
        "      }",
        "      } else {\n"
        "         assert(!indirect);\n"
        "         if (!c->temp_regs[index].reg)\n"
        "            src = nir_src_for_ssa(nir_imm_vec4(b, 0.0, 0.0, 0.0, 0.0));\n"
        "         else\n"
        "            src = nir_src_for_ssa(nir_load_reg(b, c->temp_regs[index].reg));\n"
        "      }",
        "tgsi_to_nir guard NULL temp_regs[index].reg",
    )
    replace_once(
        ttn_c,
        "   case TGSI_FILE_ADDRESS:\n"
        "      src = nir_src_for_ssa(nir_load_reg(b, c->addr_reg));",
        "   case TGSI_FILE_ADDRESS:\n"
        "      if (!c->addr_reg)\n"
        "         src = nir_src_for_ssa(nir_imm_ivec4(b, 0, 0, 0, 0));\n"
        "      else\n"
        "         src = nir_src_for_ssa(nir_load_reg(b, c->addr_reg));",
        "tgsi_to_nir guard NULL addr_reg",
    )
    replace_once(
        ttn_c,
        "   case TGSI_FILE_IMMEDIATE:\n"
        "      src = nir_src_for_ssa(c->imm_defs[index]);",
        "   case TGSI_FILE_IMMEDIATE:\n"
        "      if (!c->imm_defs[index])\n"
        "         src = nir_src_for_ssa(nir_imm_vec4(b, 0.0, 0.0, 0.0, 0.0));\n"
        "      else\n"
        "         src = nir_src_for_ssa(c->imm_defs[index]);",
        "tgsi_to_nir guard NULL imm_defs[index]",
    )
    replace_once(
        ttn_c,
        "         nir_deref_instr *deref = nir_build_deref_var(&c->build,\n"
        "                                                      c->inputs[index]);\n"
        "         return nir_src_for_ssa(nir_load_deref(&c->build, deref));",
        "         if (!c->inputs[index])\n"
        "            return nir_src_for_ssa(nir_imm_vec4(&c->build, 0.0, 0.0, 0.0, 0.0));\n"
        "         nir_deref_instr *deref = nir_build_deref_var(&c->build,\n"
        "                                                      c->inputs[index]);\n"
        "         if (c->scan->processor == PIPE_SHADER_GEOMETRY) {\n"
        "            nir_def *vtx = dim ? nir_imm_int(&c->build, dim->Index)\n"
        "                               : nir_imm_int(&c->build, 0);\n"
        "            if (dimind)\n"
        "               vtx = nir_iadd(&c->build, vtx, ttn_src_for_indirect(c, dimind));\n"
        "            deref = nir_build_deref_array(&c->build, deref, vtx);\n"
        "         }\n"
        "         return nir_src_for_ssa(nir_load_deref(&c->build, deref));",
        "tgsi_to_nir guard NULL inputs[index] + GS per-vertex 2D input deref",
    )
    replace_once(
        ttn_c,
        "   case TGSI_OPCODE_SAMPLE_D:    op = nir_texop_txd; num_srcs += 2; break;\n"
        "   case TGSI_OPCODE_SAMPLE_I:",
        "   case TGSI_OPCODE_SAMPLE_D:    op = nir_texop_txd; num_srcs += 2; break;\n"
        "   case TGSI_OPCODE_GATHER4:\n"
        "      op = nir_texop_tg4;\n"
        "      if (ti->Instruction.NumSrcRegs >= 4) { num_srcs++; shadow = true; }\n"
        "      break;\n"
        "   case TGSI_OPCODE_LOD:         op = nir_texop_lod; break;\n"
        "   case TGSI_OPCODE_SAMPLE_I:",
        "tgsi_to_nir ttn_sample support GATHER4 and LOD",
    )
    replace_once(
        ttn_c,
        "   instr->dest_type = stype;\n",
        "   instr->dest_type = stype;\n"
        "   if (op == nir_texop_tg4)\n"
        "      instr->component = ti->Src[1].Register.SwizzleX;\n",
        "tgsi_to_nir ttn_sample set tg4 component",
    )
    replace_once(
        ttn_c,
        "   case TGSI_OPCODE_SAMPLE_D:\n"
        "      instr->src[n] = nir_tex_src_for_ssa(nir_tex_src_ddx, nir_trim_vector(b, src[3], instr->coord_components - instr->is_array));\n"
        "      n++;\n"
        "      instr->src[n] = nir_tex_src_for_ssa(nir_tex_src_ddy, nir_trim_vector(b, src[4], instr->coord_components - instr->is_array));\n"
        "      n++;\n"
        "      break;",
        "   case TGSI_OPCODE_SAMPLE_D:\n"
        "      instr->src[n] = nir_tex_src_for_ssa(nir_tex_src_ddx, nir_trim_vector(b, src[3], instr->coord_components - instr->is_array));\n"
        "      n++;\n"
        "      instr->src[n] = nir_tex_src_for_ssa(nir_tex_src_ddy, nir_trim_vector(b, src[4], instr->coord_components - instr->is_array));\n"
        "      n++;\n"
        "      break;\n"
        "   case TGSI_OPCODE_GATHER4:\n"
        "      if (shadow)\n"
        "         instr->src[n++] = nir_tex_src_for_ssa(nir_tex_src_comparator, ttn_channel(b, src[3], X));\n"
        "      break;",
        "tgsi_to_nir ttn_sample handle GATHER4_C comparator",
    )
    replace_once(
        ttn_c,
        "   case TGSI_OPCODE_SAMPLE_D:\n"
        "   case TGSI_OPCODE_SAMPLE_I:\n"
        "      dst = ttn_sample(c, src);   /* TopazGpu */\n"
        "      break;",
        "   case TGSI_OPCODE_SAMPLE_D:\n"
        "   case TGSI_OPCODE_SAMPLE_I:\n"
        "   case TGSI_OPCODE_GATHER4:\n"
        "   case TGSI_OPCODE_LOD:\n"
        "      dst = ttn_sample(c, src);   /* TopazGpu */\n"
        "      break;\n"
        "   case TGSI_OPCODE_PK2H:\n"
        "      dst = nir_pack_half_2x16(b, nir_trim_vector(b, src[0], 2));\n"
        "      break;\n"
        "   case TGSI_OPCODE_UP2H:\n"
        "      dst = nir_unpack_half_2x16(b, ttn_channel(b, src[0], X));\n"
        "      break;",
        "tgsi_to_nir dispatch GATHER4/LOD/PK2H/UP2H",
    )
    replace_once(
        ttn_c,
        "         /* TopazGpu: a wrong value beats killing DWM; the opcode shows up in the debug log */\n"
        "         fprintf(stderr, \"unknown TGSI opcode: %s (result 0)\\n\",\n"
        "                 tgsi_get_opcode_name(tgsi_op));\n"
        "         dst = nir_imm_vec4(b, 0.0, 0.0, 0.0, 0.0);",
        "         /* TopazGpu: never produce a dst for 0-dst opcodes (otherwise store_reg gets reg=NULL\n"
        "          * and crashes in add_defs_uses at d3d10umd.dll+0x1954a0!). */\n"
        "         fprintf(stderr, \"unknown TGSI opcode: %s (result 0)\\n\",\n"
        "                 tgsi_get_opcode_name(tgsi_op));\n"
        "         if (tgsi_inst->Instruction.NumDstRegs > 0)\n"
        "            dst = nir_imm_vec4(b, 0.0, 0.0, 0.0, 0.0);",
        "tgsi_to_nir guard NumDstRegs>0 on unknown TGSI opcode",
    )
    replace_once(
        ttn_c,
        "      if (tgsi_dst->Register.Indirect) {\n"
        "         nir_def *indirect = ttn_src_for_indirect(c, &tgsi_dst->Indirect);\n"
        "         nir_store_reg_indirect(b, dst, reg, indirect, .base = base_offset,\n"
        "                                .write_mask = tgsi_dst->Register.WriteMask);\n"
        "      } else {\n"
        "         nir_build_store_reg(b, dst, reg, .base = base_offset,\n"
        "                             .write_mask = tgsi_dst->Register.WriteMask);\n"
        "      }",
        "      if (!reg)\n"
        "         return;\n\n"
        "      if (tgsi_dst->Register.Indirect) {\n"
        "         nir_def *indirect = ttn_src_for_indirect(c, &tgsi_dst->Indirect);\n"
        "         nir_store_reg_indirect(b, dst, reg, indirect, .base = base_offset,\n"
        "                                .write_mask = tgsi_dst->Register.WriteMask);\n"
        "      } else {\n"
        "         nir_build_store_reg(b, dst, reg, .base = base_offset,\n"
        "                             .write_mask = tgsi_dst->Register.WriteMask);\n"
        "      }",
        "tgsi_to_nir guard NULL reg before nir_build_store_reg",
    )
    replace_once(
        ttn_c,
        "   if (ttn_topaz_flag(\"TOPAZ_SVSWZ\")) {\n"
        "      /* the SM4 resource swizzle (t0.wxyz, ...) applies to the sampled value */\n"
        "      unsigned swz[4] = { ti->Src[1].Register.SwizzleX, ti->Src[1].Register.SwizzleY,\n"
        "                          ti->Src[1].Register.SwizzleZ, ti->Src[1].Register.SwizzleW };\n"
        "      if (swz[0] != 0 || swz[1] != 1 || swz[2] != 2 || swz[3] != 3)\n"
        "         res = nir_swizzle(b, res, swz, 4);\n"
        "   }",
        "   /* SM4/SM5 resource swizzle (t1.xxxx / t1.xxyx / t0.wxyz) MUST be ON by default for\n"
        "    * YUV/I420/NV12 planar video, R8/A8 masks, and BGRA swizzles (skip for GATHER4 where\n"
        "    * Src[1].SwizzleX selects the gathered component). Set TOPAZ_SVSWZ=0 to disable. */\n"
        "   if (op != nir_texop_tg4 && !(getenv(\"TOPAZ_SVSWZ\") && getenv(\"TOPAZ_SVSWZ\")[0] == '0')) {\n"
        "      unsigned swz[4] = { ti->Src[1].Register.SwizzleX, ti->Src[1].Register.SwizzleY,\n"
        "                          ti->Src[1].Register.SwizzleZ, ti->Src[1].Register.SwizzleW };\n"
        "      if (swz[0] != 0 || swz[1] != 1 || swz[2] != 2 || swz[3] != 3)\n"
        "         res = nir_swizzle(b, res, swz, 4);\n"
        "   }",
        "tgsi_to_nir enable SM4/SM5 resource swizzle by default (fixes green video & pink masks)",
    )
    replace_once(
        ttn_c,
        "   qlv = nir_tex_instr_create(b->shader, 0);\n"
        "   qlv->op = nir_texop_query_levels;\n"
        "   qlv->dest_type = nir_type_uint32;\n"
        "   qlv->sampler_dim = txs->sampler_dim;\n"
        "   qlv->is_array = txs->is_array;\n"
        "   qlv->texture_index = sview;\n\n"
        "   if (target != TGSI_TEXTURE_BUFFER && target != TGSI_TEXTURE_2D_MSAA &&\n"
        "       target != TGSI_TEXTURE_2D_ARRAY_MSAA) {\n"
        "      txs->num_srcs = 1;\n"
        "      /* the SM4 operand is an integer already */\n"
        "      txs->src[0] = nir_tex_src_for_ssa(nir_tex_src_lod, ttn_channel(b, src[0], X));\n"
        "   } else {\n"
        "      txs->num_srcs = 0;\n"
        "   }\n\n"
        "   nir_def_init(&txs->instr, &txs->def, nir_tex_instr_dest_size(txs), 32);\n"
        "   nir_builder_instr_insert(b, &txs->instr);\n"
        "   nir_def_init(&qlv->instr, &qlv->def, 1, 32);\n"
        "   nir_builder_instr_insert(b, &qlv->instr);\n\n"
        "   return nir_vector_insert_imm(b, nir_pad_vector_imm_int(b, &txs->def, 0, 4), &qlv->def, 3);",
        "   nir_def *levels_def = NULL;\n"
        "   if (target != TGSI_TEXTURE_BUFFER && target != TGSI_TEXTURE_2D_MSAA &&\n"
        "       target != TGSI_TEXTURE_2D_ARRAY_MSAA) {\n"
        "      txs->num_srcs = 1;\n"
        "      /* the SM4 operand is an integer already */\n"
        "      txs->src[0] = nir_tex_src_for_ssa(nir_tex_src_lod, ttn_channel(b, src[0], X));\n"
        "      nir_def_init(&txs->instr, &txs->def, nir_tex_instr_dest_size(txs), 32);\n"
        "      nir_builder_instr_insert(b, &txs->instr);\n\n"
        "      qlv = nir_tex_instr_create(b->shader, 0);\n"
        "      qlv->op = nir_texop_query_levels;\n"
        "      qlv->dest_type = nir_type_uint32;\n"
        "      qlv->sampler_dim = txs->sampler_dim;\n"
        "      qlv->is_array = txs->is_array;\n"
        "      qlv->texture_index = sview;\n"
        "      nir_def_init(&qlv->instr, &qlv->def, 1, 32);\n"
        "      nir_builder_instr_insert(b, &qlv->instr);\n"
        "      levels_def = &qlv->def;\n"
        "   } else {\n"
        "      txs->num_srcs = 0;\n"
        "      nir_def_init(&txs->instr, &txs->def, nir_tex_instr_dest_size(txs), 32);\n"
        "      nir_builder_instr_insert(b, &txs->instr);\n"
        "      levels_def = nir_imm_int(b, 1);\n"
        "   }\n\n"
        "   return nir_vector_insert_imm(b, nir_pad_vector_imm_int(b, &txs->def, 0, 4), levels_def, 3);",
        "tgsi_to_nir ttn_sviewinfo skip query_levels on buffer/MSAA targets",
    )
    replace_once(
        ttn_c,
        "   case TGSI_OPCODE_SVIEWINFO:\n"
        "      if (ttn_topaz_flag(\"TOPAZ_SVINFO\")) {\n"
        "         dst = ttn_sviewinfo(c, src);\n"
        "         break;\n"
        "      }",
        "   case TGSI_OPCODE_SVIEWINFO:\n"
        "      if (!(getenv(\"TOPAZ_SVINFO\") && getenv(\"TOPAZ_SVINFO\")[0] == '0')) {\n"
        "         dst = ttn_sviewinfo(c, src);\n"
        "         break;\n"
        "      }",
        "tgsi_to_nir enable SVIEWINFO (resinfo/GetDimensions) by default",
    )
    replace_once(
        ttn_c,
        "      nir_variable *var = c->outputs[i];\n"
        "      if (!var)\n"
        "         continue;",
        "      nir_variable *var = c->outputs[i];\n"
        "      if (!var || !c->output_regs[i].reg)\n"
        "         continue;",
        "tgsi_to_nir guard NULL output_regs[i].reg in ttn_add_output_stores",
    )

    # 15. 120 Hz CPU/GPU 1-frame pipelining: add prevPresentFence to Device & release on DestroyDevice
    replace_once(
        state_h,
        "   struct gdikmt_context *topazCtx; /* TopazGpu C2: WDDM context for pfnPresentCb */",
        "   struct gdikmt_context *topazCtx; /* TopazGpu C2: WDDM context for pfnPresentCb */\n"
        "   struct pipe_fence_handle *prevPresentFence; /* 1-frame CPU/GPU overlap fence */",
        "State.h add Device::prevPresentFence",
    )
    replace_once(
        device_cpp,
        "   Device *pDevice = CastDevice(hDevice);\n   struct pipe_context *pipe = pDevice->pipe;\n\n   pipe->flush(pipe, NULL, 0);",
        "   Device *pDevice = CastDevice(hDevice);\n   struct pipe_context *pipe = pDevice->pipe;\n\n"
        "   if (pDevice->prevPresentFence && pDevice->screen) {\n"
        "      pDevice->screen->fence_reference(pDevice->screen, &pDevice->prevPresentFence, NULL);\n"
        "   }\n"
        "   pipe->flush(pipe, NULL, 0);",
        "Device.cpp DestroyDevice release prevPresentFence",
    )

    # 16. CRITICAL WINDOWS STACK OVERFLOW FIX (0xC00000FD in dwm.exe / 0x80000001 in LogonUI & TabTip):
    #     Windows DWM/WinRT/LogonUI threads have only 128-256 KiB stack (vs 8 MiB on Linux).
    #     Heap-allocate EVERY large compiler struct so EVERY function in d3d10umd.dll,
    #     vulkan_freedreno.dll, and adreno740_ogl.dll stays < 8 KiB stack frame!
    #     (a) ShaderTGSI.c: struct Shader_xlate sx was 90,160 bytes on stack! Also fix
    #         upstream typo sizeof(struct Shader_call) -> sizeof(struct Shader_label).
    replace_once(
        st_c,
        "   struct Shader_xlate sx;\n"
        "   struct Shader_parser parser;\n"
        "   struct ureg_program *ureg = NULL;\n"
        "   struct Shader_opcode opcode;\n"
        "   const struct tgsi_token *tokens = NULL;\n"
        "   uint nr_tokens;\n"
        "   bool shader_dumped = false;\n"
        "   bool inside_sub = false;\n"
        "   uint i, j;\n\n"
        "   memset(&sx, 0, sizeof sx);",
        "   struct Shader_xlate *sx_heap = CALLOC_STRUCT(Shader_xlate);\n"
        "   if (!sx_heap)\n"
        "      return NULL;\n"
        "#define sx (*sx_heap)\n"
        "   struct Shader_parser parser;\n"
        "   struct ureg_program *ureg = NULL;\n"
        "   struct Shader_opcode opcode;\n"
        "   const struct tgsi_token *tokens = NULL;\n"
        "   uint nr_tokens;\n"
        "   bool shader_dumped = false;\n"
        "   bool inside_sub = false;\n"
        "   uint i, j;",
        "ShaderTGSI heap-allocate 90KB Shader_xlate off stack",
    )
    replace_once(
        st_c,
        "   sx.labels = (struct Shader_label *)MALLOC(sx.max_labels *\n"
        "                                             sizeof(struct Shader_call));",
        "   sx.labels = (struct Shader_label *)MALLOC(sx.max_labels *\n"
        "                                             sizeof(struct Shader_label));",
        "ShaderTGSI fix sizeof(struct Shader_label) allocation typo",
    )
    replace_once(
        st_c,
        "   if (st_debug & ST_DEBUG_TGSI) {\n"
        "      tgsi_dump(tokens, 0);\n"
        "   }\n\n"
        "   return tokens;\n}",
        "   if (st_debug & ST_DEBUG_TGSI) {\n"
        "      tgsi_dump(tokens, 0);\n"
        "   }\n\n"
        "#undef sx\n"
        "   FREE(sx_heap);\n"
        "   return tokens;\n}",
        "ShaderTGSI free heap-allocated Shader_xlate",
    )

    #     (b) ir3_lower_parallelcopy.c: struct copy_ctx ctx was 12,384 bytes on stack!
    pc_c = root / "src/freedreno/ir3/ir3_lower_parallelcopy.c"
    replace_once(
        pc_c,
        "static void\n"
        "handle_copies(struct ir3_shader_variant *v, struct ir3_instruction *instr,\n"
        "              struct copy_entry *entries, unsigned entry_count)\n"
        "{\n"
        "   struct copy_ctx ctx;\n\n"
        "   /* handle shared copies first */\n"
        "   ctx.entry_count = 0;\n"
        "   for (unsigned i = 0; i < entry_count; i++) {\n"
        "      if (entries[i].flags & IR3_REG_SHARED)\n"
        "         ctx.entries[ctx.entry_count++] = entries[i];\n"
        "   }\n"
        "   _handle_copies(v->compiler, instr, &ctx);\n\n"
        "   if (v->mergedregs) {\n"
        "      /* Half regs and full regs are in the same file, so handle everything\n"
        "       * at once.\n"
        "       */\n"
        "      ctx.entry_count = 0;\n"
        "      for (unsigned i = 0; i < entry_count; i++) {\n"
        "         if (!(entries[i].flags & IR3_REG_SHARED))\n"
        "            ctx.entries[ctx.entry_count++] = entries[i];\n"
        "      }\n"
        "      _handle_copies(v->compiler, instr, &ctx);\n"
        "   } else {\n"
        "      /* There may be both half copies and full copies, so we have to split\n"
        "       * them up since they don't interfere.\n"
        "       */\n"
        "      ctx.entry_count = 0;\n"
        "      for (unsigned i = 0; i < entry_count; i++) {\n"
        "         if (entries[i].flags & IR3_REG_HALF)\n"
        "            ctx.entries[ctx.entry_count++] = entries[i];\n"
        "      }\n"
        "      _handle_copies(v->compiler, instr, &ctx);\n\n"
        "      ctx.entry_count = 0;\n"
        "      for (unsigned i = 0; i < entry_count; i++) {\n"
        "         if (!(entries[i].flags & (IR3_REG_HALF | IR3_REG_SHARED)))\n"
        "            ctx.entries[ctx.entry_count++] = entries[i];\n"
        "      }\n"
        "      _handle_copies(v->compiler, instr, &ctx);\n"
        "   }\n"
        "}",
        "static void\n"
        "handle_copies(struct ir3_shader_variant *v, struct ir3_instruction *instr,\n"
        "              struct copy_entry *entries, unsigned entry_count)\n"
        "{\n"
        "   struct copy_ctx *ctx = malloc(sizeof(*ctx));\n"
        "   if (!ctx)\n"
        "      return;\n\n"
        "   /* handle shared copies first */\n"
        "   ctx->entry_count = 0;\n"
        "   for (unsigned i = 0; i < entry_count; i++) {\n"
        "      if (entries[i].flags & IR3_REG_SHARED)\n"
        "         ctx->entries[ctx->entry_count++] = entries[i];\n"
        "   }\n"
        "   _handle_copies(v->compiler, instr, ctx);\n\n"
        "   if (v->mergedregs) {\n"
        "      ctx->entry_count = 0;\n"
        "      for (unsigned i = 0; i < entry_count; i++) {\n"
        "         if (!(entries[i].flags & IR3_REG_SHARED))\n"
        "            ctx->entries[ctx->entry_count++] = entries[i];\n"
        "      }\n"
        "      _handle_copies(v->compiler, instr, ctx);\n"
        "   } else {\n"
        "      ctx->entry_count = 0;\n"
        "      for (unsigned i = 0; i < entry_count; i++) {\n"
        "         if (entries[i].flags & IR3_REG_HALF)\n"
        "            ctx->entries[ctx->entry_count++] = entries[i];\n"
        "      }\n"
        "      _handle_copies(v->compiler, instr, ctx);\n\n"
        "      ctx->entry_count = 0;\n"
        "      for (unsigned i = 0; i < entry_count; i++) {\n"
        "         if (!(entries[i].flags & (IR3_REG_HALF | IR3_REG_SHARED)))\n"
        "            ctx->entries[ctx->entry_count++] = entries[i];\n"
        "      }\n"
        "      _handle_copies(v->compiler, instr, ctx);\n"
        "   }\n"
        "   free(ctx);\n"
        "}",
        "ir3_lower_parallelcopy heap-allocate 12.4KB copy_ctx off stack",
    )

    #     (c) ir3_postsched.c: struct ir3_postsched_deps_state was 8,608 bytes on stack!
    ps_c = root / "src/freedreno/ir3/ir3_postsched.c"
    replace_once(
        ps_c,
        "static void\n"
        "calculate_forward_deps(struct ir3_postsched_ctx *ctx)\n"
        "{\n"
        "   struct ir3_postsched_deps_state state = {\n"
        "      .ctx = ctx,\n"
        "      .direction = F,\n"
        "      .merged = ctx->v->mergedregs,\n"
        "   };\n\n"
        "   foreach_instr (instr, &ctx->unscheduled_list) {\n"
        "      calculate_deps(&state, instr->data);\n"
        "   }\n"
        "}\n\n"
        "static void\n"
        "calculate_reverse_deps(struct ir3_postsched_ctx *ctx)\n"
        "{\n"
        "   struct ir3_postsched_deps_state state = {\n"
        "      .ctx = ctx,\n"
        "      .direction = R,\n"
        "      .merged = ctx->v->mergedregs,\n"
        "   };\n\n"
        "   foreach_instr_rev (instr, &ctx->unscheduled_list) {\n"
        "      calculate_deps(&state, instr->data);\n"
        "   }\n"
        "}",
        "static void\n"
        "calculate_forward_deps(struct ir3_postsched_ctx *ctx)\n"
        "{\n"
        "   struct ir3_postsched_deps_state *state =\n"
        "      rzalloc(ctx->mem_ctx, struct ir3_postsched_deps_state);\n"
        "   if (!state)\n"
        "      return;\n"
        "   state->ctx = ctx;\n"
        "   state->direction = F;\n"
        "   state->merged = ctx->v->mergedregs;\n\n"
        "   foreach_instr (instr, &ctx->unscheduled_list) {\n"
        "      calculate_deps(state, instr->data);\n"
        "   }\n"
        "   ralloc_free(state);\n"
        "}\n\n"
        "static void\n"
        "calculate_reverse_deps(struct ir3_postsched_ctx *ctx)\n"
        "{\n"
        "   struct ir3_postsched_deps_state *state =\n"
        "      rzalloc(ctx->mem_ctx, struct ir3_postsched_deps_state);\n"
        "   if (!state)\n"
        "      return;\n"
        "   state->ctx = ctx;\n"
        "   state->direction = R;\n"
        "   state->merged = ctx->v->mergedregs;\n\n"
        "   foreach_instr_rev (instr, &ctx->unscheduled_list) {\n"
        "      calculate_deps(state, instr->data);\n"
        "   }\n"
        "   ralloc_free(state);\n"
        "}",
        "ir3_postsched heap-allocate 8.6KB ir3_postsched_deps_state off stack",
    )

    #     (d) a2xx/ir2.c & a2xx/ir2_assemble.c (114KB & 31KB dead A2xx frames - clean for <16KB CI gate!)
    ir2_c = root / "src/gallium/drivers/freedreno/a2xx/ir2.c"
    if ir2_c.is_file():
        replace_once(
            ir2_c,
            "   struct ir2_context ctx = {};\n"
            "   bool binning = !fp && so->type == MESA_SHADER_VERTEX;\n\n"
            "   if (fp)\n"
            "      so->variant[variant].f = fp->variant[0].f;\n\n"
            "   ctx.so = so;\n"
            "   ctx.info = &so->variant[variant].info;\n"
            "   ctx.f = &so->variant[variant].f;\n"
            "   ctx.info->max_reg = -1;\n\n"
            "   /* convert nir to internal representation */\n"
            "   ir2_nir_compile(&ctx, binning);\n\n"
            "   /* copy propagate srcs */\n"
            "   cp_src(&ctx);\n\n"
            "   /* get ref_counts and kill non-needed instructions */\n"
            "   ra_count_refs(&ctx);\n\n"
            "   /* remove movs used to write outputs */\n"
            "   cp_export(&ctx);\n\n"
            "   /* instruction order.. and vector->scalar conversions */\n"
            "   schedule_instrs(&ctx);\n\n"
            "   /* finally, assemble to bitcode */\n"
            "   assemble(&ctx, binning);",
            "   struct ir2_context *ctx = calloc(1, sizeof(*ctx));\n"
            "   if (!ctx)\n"
            "      return;\n"
            "   bool binning = !fp && so->type == MESA_SHADER_VERTEX;\n\n"
            "   if (fp)\n"
            "      so->variant[variant].f = fp->variant[0].f;\n\n"
            "   ctx->so = so;\n"
            "   ctx->info = &so->variant[variant].info;\n"
            "   ctx->f = &so->variant[variant].f;\n"
            "   ctx->info->max_reg = -1;\n\n"
            "   ir2_nir_compile(ctx, binning);\n"
            "   cp_src(ctx);\n"
            "   ra_count_refs(ctx);\n"
            "   cp_export(ctx);\n"
            "   schedule_instrs(ctx);\n"
            "   assemble(ctx, binning);\n"
            "   free(ctx);",
            "ir2_compile heap-allocate 114KB ir2_context off stack",
        )
    ir2_asm = root / "src/gallium/drivers/freedreno/a2xx/ir2_assemble.c"
    if ir2_asm.is_file():
        replace_once(
            ir2_asm,
            "   instr_cf_t cfs[384];\n"
            "   instr_t bytecode[384], bc;",
            "   instr_cf_t *cfs = calloc(384, sizeof(*cfs));\n"
            "   instr_t *bytecode = calloc(384, sizeof(*bytecode));\n"
            "   instr_t bc;\n"
            "   if (!cfs || !bytecode) { free(cfs); free(bytecode); return; }",
            "ir2_assemble heap-allocate 31KB cfs/bytecode off stack",
        )
        replace_once(
            ir2_asm,
            "   if (FD_DBG(DISASM)) {\n"
            "      DBG(\"disassemble: type=%d\", ctx->so->type);\n"
            "      disasm_a2xx(dwords, sizedwords, 0, ctx->so->type);\n"
            "   }\n}",
            "   if (FD_DBG(DISASM)) {\n"
            "      DBG(\"disassemble: type=%d\", ctx->so->type);\n"
            "      disasm_a2xx(dwords, sizedwords, 0, ctx->so->type);\n"
            "   }\n"
            "   free(cfs);\n"
            "   free(bytecode);\n}",
            "ir2_assemble free heap-allocated cfs/bytecode",
        )

    # 17. Fix mspaint.exe crash (0xC000001D brk #0x1 @ ttn_compile_init / unreachable("unhandled TGSI property")):
    #     Direct2D / Win2D shaders in Windows 11 Paint emit Geometry Shader properties
    #     (TGSI_PROPERTY_GS_INPUT_PRIM / GS_OUTPUT_PRIM / GS_MAX_OUTPUT_VERTICES) and/or
    #     TGSI_PROPERTY_NUM_CULLDIST_ENABLED. Handle every standard Gallium/D3D11 TGSI property,
    #     replace fatal default unreachable() with a non-fatal warning, add GS input/EMIT/ENDPRIM
    #     + sysval PRIMID/INVOCATIONID/SAMPLEPOS/SAMPLEMASK support, and fix SV_CullDistance +
    #     compact_arrays lowering on Freedreno.
    replace_once(
        ttn_c,
        "      case TGSI_PROPERTY_NUM_CLIPDIST_ENABLED:\n"
        "         s->info.clip_distance_array_size = value;\n"
        "         break;\n"
        "      case TGSI_PROPERTY_LEGACY_MATH_RULES:\n"
        "         s->info.use_legacy_math_rules = value;\n"
        "         break;\n"
        "      default:\n"
        "         if (value) {\n"
        "            fprintf(stderr, \"tgsi_to_nir: unhandled TGSI property %u = %u\\n\",\n"
        "                    i, value);\n"
        "            unreachable(\"unhandled TGSI property\");\n"
        "         }\n"
        "      }",
        "      case TGSI_PROPERTY_NUM_CLIPDIST_ENABLED:\n"
        "         s->info.clip_distance_array_size = value;\n"
        "         break;\n"
        "      case TGSI_PROPERTY_NUM_CULLDIST_ENABLED:\n"
        "         s->info.cull_distance_array_size = value;\n"
        "         break;\n"
        "      case TGSI_PROPERTY_GS_INPUT_PRIM:\n"
        "         if (s->info.stage == MESA_SHADER_GEOMETRY) {\n"
        "            s->info.gs.input_primitive = (enum mesa_prim)value;\n"
        "            s->info.gs.vertices_in = mesa_vertices_per_prim((enum mesa_prim)value);\n"
        "         }\n"
        "         break;\n"
        "      case TGSI_PROPERTY_GS_OUTPUT_PRIM:\n"
        "         if (s->info.stage == MESA_SHADER_GEOMETRY)\n"
        "            s->info.gs.output_primitive = (enum mesa_prim)value;\n"
        "         break;\n"
        "      case TGSI_PROPERTY_GS_MAX_OUTPUT_VERTICES:\n"
        "         if (s->info.stage == MESA_SHADER_GEOMETRY)\n"
        "            s->info.gs.vertices_out = value;\n"
        "         break;\n"
        "      case TGSI_PROPERTY_GS_INVOCATIONS:\n"
        "         if (s->info.stage == MESA_SHADER_GEOMETRY)\n"
        "            s->info.gs.invocations = value ? value : 1;\n"
        "         break;\n"
        "      case TGSI_PROPERTY_FS_EARLY_DEPTH_STENCIL:\n"
        "         if (s->info.stage == MESA_SHADER_FRAGMENT)\n"
        "            s->info.fs.early_fragment_tests = value;\n"
        "         break;\n"
        "      case TGSI_PROPERTY_FS_POST_DEPTH_COVERAGE:\n"
        "         if (s->info.stage == MESA_SHADER_FRAGMENT)\n"
        "            s->info.fs.post_depth_coverage = value;\n"
        "         break;\n"
        "      case TGSI_PROPERTY_LAYER_VIEWPORT_RELATIVE:\n"
        "         s->info.layer_viewport_relative = value;\n"
        "         break;\n"
        "      case TGSI_PROPERTY_FS_BLEND_EQUATION_ADVANCED:\n"
        "         if (s->info.stage == MESA_SHADER_FRAGMENT)\n"
        "            s->info.fs.advanced_blend_modes = value;\n"
        "         break;\n"
        "      case TGSI_PROPERTY_TCS_VERTICES_OUT:\n"
        "         if (s->info.stage == MESA_SHADER_TESS_CTRL)\n"
        "            s->info.tess.tcs_vertices_out = value;\n"
        "         break;\n"
        "      case TGSI_PROPERTY_TES_PRIM_MODE:\n"
        "         if (s->info.stage == MESA_SHADER_TESS_EVAL && value) {\n"
        "            if (value == MESA_PRIM_TRIANGLES)\n"
        "               s->info.tess._primitive_mode = TESS_PRIMITIVE_TRIANGLES;\n"
        "            else if (value == MESA_PRIM_QUADS)\n"
        "               s->info.tess._primitive_mode = TESS_PRIMITIVE_QUADS;\n"
        "            else if (value == MESA_PRIM_LINES)\n"
        "               s->info.tess._primitive_mode = TESS_PRIMITIVE_ISOLINES;\n"
        "         }\n"
        "         break;\n"
        "      case TGSI_PROPERTY_TES_SPACING:\n"
        "         if (s->info.stage == MESA_SHADER_TESS_EVAL) {\n"
        "            if (value == PIPE_TESS_SPACING_EQUAL)\n"
        "               s->info.tess.spacing = TESS_SPACING_EQUAL;\n"
        "            else if (value == PIPE_TESS_SPACING_FRACTIONAL_ODD)\n"
        "               s->info.tess.spacing = TESS_SPACING_FRACTIONAL_ODD;\n"
        "            else if (value == PIPE_TESS_SPACING_FRACTIONAL_EVEN)\n"
        "               s->info.tess.spacing = TESS_SPACING_FRACTIONAL_EVEN;\n"
        "         }\n"
        "         break;\n"
        "      case TGSI_PROPERTY_TES_VERTEX_ORDER_CW:\n"
        "         if (s->info.stage == MESA_SHADER_TESS_EVAL)\n"
        "            s->info.tess.ccw = !value;\n"
        "         break;\n"
        "      case TGSI_PROPERTY_TES_POINT_MODE:\n"
        "         if (s->info.stage == MESA_SHADER_TESS_EVAL)\n"
        "            s->info.tess.point_mode = value;\n"
        "         break;\n"
        "      case TGSI_PROPERTY_VS_PROHIBIT_UCPS:\n"
        "      case TGSI_PROPERTY_SEPARABLE_PROGRAM:\n"
        "         break;\n"
        "      case TGSI_PROPERTY_LEGACY_MATH_RULES:\n"
        "         s->info.use_legacy_math_rules = value;\n"
        "         break;\n"
        "      default:\n"
        "         if (value) {\n"
        "            fprintf(stderr, \"tgsi_to_nir: ignoring unhandled TGSI property %u = %u\\n\",\n"
        "                    i, value);\n"
        "         }\n"
        "         break;\n"
        "      }",
        "tgsi_to_nir handle all standard TGSI properties + non-fatal default (fixes mspaint 0xC000001D)",
    )
    replace_once(
        ttn_c,
        "            } else {\n"
        "               assert(!decl->Declaration.Semantic);\n"
        "               var->data.location = VERT_ATTRIB_GENERIC0 + idx;\n"
        "            }",
        "            } else if (c->scan->processor == PIPE_SHADER_GEOMETRY) {\n"
        "               var->data.location =\n"
        "                  tgsi_varying_semantic_to_slot(decl->Semantic.Name,\n"
        "                                                decl->Semantic.Index);\n"
        "               unsigned vtx_in = b->shader->info.gs.vertices_in ?\n"
        "                                 b->shader->info.gs.vertices_in : 1;\n"
        "               var->type = glsl_array_type(var->type, vtx_in, 0);\n"
        "            } else {\n"
        "               assert(!decl->Declaration.Semantic);\n"
        "               var->data.location = VERT_ATTRIB_GENERIC0 + idx;\n"
        "            }",
        "tgsi_to_nir declare GS per-vertex arrayed inputs with semantic locations",
    )
    replace_once(
        ttn_c,
        "               } else if (b->shader->options->compact_arrays &&\n"
        "                          var->data.location == VARYING_SLOT_CLIP_DIST0) {\n"
        "                  var->type = glsl_array_type(glsl_float_type(),\n"
        "                                              b->shader->info.clip_distance_array_size,\n"
        "                                              sizeof(float));\n"
        "                  c->clipdist = var;\n"
        "               }",
        "               } else if (b->shader->options->compact_arrays &&\n"
        "                          var->data.location == VARYING_SLOT_CLIP_DIST0) {\n"
        "                  unsigned clip_cull = b->shader->info.clip_distance_array_size +\n"
        "                                       b->shader->info.cull_distance_array_size;\n"
        "                  var->type = glsl_array_type(glsl_float_type(),\n"
        "                                              clip_cull ? clip_cull : 4,\n"
        "                                              sizeof(float));\n"
        "                  c->clipdist = var;\n"
        "               }",
        "tgsi_to_nir size compact CLIP_DIST0 array for clip+cull distances",
    )
    replace_once(
        ttn_c,
        "      case TGSI_SEMANTIC_SAMPLEID:\n"
        "         load = nir_load_sample_id(b);\n"
        "         b->shader->info.fs.uses_sample_shading = true;\n"
        "         break;\n"
        "      default:\n"
        "         unreachable(\"bad system value\");\n"
        "      }",
        "      case TGSI_SEMANTIC_SAMPLEID:\n"
        "         load = nir_load_sample_id(b);\n"
        "         b->shader->info.fs.uses_sample_shading = true;\n"
        "         break;\n"
        "      case TGSI_SEMANTIC_PRIMID:\n"
        "         load = nir_load_primitive_id(b);\n"
        "         break;\n"
        "      case TGSI_SEMANTIC_INVOCATIONID:\n"
        "         load = nir_load_invocation_id(b);\n"
        "         break;\n"
        "      case TGSI_SEMANTIC_SAMPLEPOS:\n"
        "         load = nir_load_sample_pos(b);\n"
        "         break;\n"
        "      case TGSI_SEMANTIC_SAMPLEMASK:\n"
        "         load = nir_load_sample_mask_in(b);\n"
        "         break;\n"
        "      default:\n"
        "         fprintf(stderr, \"tgsi_to_nir: ignoring unhandled system value %u\\n\",\n"
        "                 c->scan->system_value_semantic_name[index]);\n"
        "         load = nir_imm_int(b, 0);\n"
        "         break;\n"
        "      }",
        "tgsi_to_nir handle PRIMID/INVOCATIONID/SAMPLEPOS/SAMPLEMASK + non-fatal sysval default",
    )
    replace_once(
        ttn_c,
        "static void\nttn_emit_instruction(struct ttn_compile *c)",
        "static void ttn_add_output_stores(struct ttn_compile *c);\n\n"
        "static void\nttn_emit_instruction(struct ttn_compile *c)",
        "tgsi_to_nir forward-declare ttn_add_output_stores for GS EMIT",
    )
    replace_once(
        ttn_c,
        "   case TGSI_OPCODE_BARRIER:\n"
        "      ttn_barrier(b);\n"
        "      break;",
        "   case TGSI_OPCODE_BARRIER:\n"
        "      ttn_barrier(b);\n"
        "      break;\n\n"
        "   case TGSI_OPCODE_EMIT:\n"
        "      if (b->shader->info.stage == MESA_SHADER_GEOMETRY) {\n"
        "         ttn_add_output_stores(c);\n"
        "         nir_emit_vertex(b, .stream_id = 0);\n"
        "         b->shader->info.gs.active_stream_mask |= 1;\n"
        "      }\n"
        "      break;\n\n"
        "   case TGSI_OPCODE_ENDPRIM:\n"
        "      if (b->shader->info.stage == MESA_SHADER_GEOMETRY) {\n"
        "         nir_end_primitive(b, .stream_id = 0);\n"
        "         b->shader->info.gs.uses_end_primitive = true;\n"
        "      }\n"
        "      break;",
        "tgsi_to_nir emit GS nir_emit_vertex and nir_end_primitive",
    )
    replace_once(
        ttn_c,
        "         if (var->data.location == VARYING_SLOT_CLIP_DIST0)\n"
        "            store_mask = BITFIELD_MASK(MIN2(c->build.shader->info.clip_distance_array_size, 4));\n"
        "         else if (var->data.location == VARYING_SLOT_CLIP_DIST1) {\n"
        "            if (c->build.shader->info.clip_distance_array_size > 4)\n"
        "               store_mask = BITFIELD_MASK(c->build.shader->info.clip_distance_array_size - 4);\n"
        "            else\n"
        "               store_mask = 0;\n"
        "         }\n"
        "      }\n\n"
        "      if (b->shader->options->compact_arrays &&\n"
        "          (var->data.location == VARYING_SLOT_CLIP_DIST0 ||\n"
        "           var->data.location == VARYING_SLOT_CLIP_DIST1)) {\n"
        "         if (!store_mask)\n"
        "            continue;\n\n"
        "         nir_deref_instr *deref = nir_build_deref_var(b, c->clipdist);\n"
        "         nir_def *zero = nir_imm_zero(b, 1, 32);\n"
        "         unsigned offset = var->data.location == VARYING_SLOT_CLIP_DIST1 ? 4 : 0;\n"
        "         unsigned size = var->data.location == VARYING_SLOT_CLIP_DIST1 ?\n"
        "                          b->shader->info.clip_distance_array_size :\n"
        "                          MIN2(4, b->shader->info.clip_distance_array_size);",
        "         unsigned clip_cull = c->build.shader->info.clip_distance_array_size +\n"
        "                              c->build.shader->info.cull_distance_array_size;\n"
        "         if (var->data.location == VARYING_SLOT_CLIP_DIST0)\n"
        "            store_mask = BITFIELD_MASK(MIN2(clip_cull, 4));\n"
        "         else if (var->data.location == VARYING_SLOT_CLIP_DIST1) {\n"
        "            if (clip_cull > 4)\n"
        "               store_mask = BITFIELD_MASK(clip_cull - 4);\n"
        "            else\n"
        "               store_mask = 0;\n"
        "         }\n"
        "      }\n\n"
        "      if (b->shader->options->compact_arrays &&\n"
        "          (var->data.location == VARYING_SLOT_CLIP_DIST0 ||\n"
        "           var->data.location == VARYING_SLOT_CLIP_DIST1)) {\n"
        "         if (!store_mask || !c->clipdist)\n"
        "            continue;\n\n"
        "         nir_deref_instr *deref = nir_build_deref_var(b, c->clipdist);\n"
        "         nir_def *zero = nir_imm_zero(b, 1, 32);\n"
        "         unsigned offset = var->data.location == VARYING_SLOT_CLIP_DIST1 ? 4 : 0;\n"
        "         unsigned clip_cull = b->shader->info.clip_distance_array_size +\n"
        "                              b->shader->info.cull_distance_array_size;\n"
        "         unsigned size = var->data.location == VARYING_SLOT_CLIP_DIST1 ?\n"
        "                          clip_cull :\n"
        "                          MIN2(4, clip_cull);",
        "tgsi_to_nir ttn_add_output_stores include cull_distance + NULL clipdist guard",
    )
    replace_once(
        ttn_c,
        "   nir_variable *dist0 = nir_find_variable_with_location(nir, nir_var_shader_out, VARYING_SLOT_CLIP_DIST0);\n"
        "   nir_variable *dist1 = nir_find_variable_with_location(nir, nir_var_shader_out, VARYING_SLOT_CLIP_DIST1);\n"
        "   /* resize VARYING_SLOT_CLIP_DIST0 to the full array size */\n"
        "   dist0->type = glsl_array_type(glsl_float_type(), nir->info.clip_distance_array_size, sizeof(float));",
        "   nir_variable *dist0 = nir_find_variable_with_location(nir, nir_var_shader_out, VARYING_SLOT_CLIP_DIST0);\n"
        "   nir_variable *dist1 = nir_find_variable_with_location(nir, nir_var_shader_out, VARYING_SLOT_CLIP_DIST1);\n"
        "   unsigned clip_cull = nir->info.clip_distance_array_size + nir->info.cull_distance_array_size;\n"
        "   if (!dist0 || !clip_cull)\n"
        "      return false;\n"
        "   /* resize VARYING_SLOT_CLIP_DIST0 to the full array size */\n"
        "   dist0->type = glsl_array_type(glsl_float_type(), clip_cull, sizeof(float));",
        "tgsi_to_nir lower_clipdistance_to_array support cull_distance + NULL guard",
    )
    replace_once(
        ttn_c,
        "            nir_deref_instr *deref = nir_src_as_deref(intr->src[0]);\n"
        "            nir_variable *var = nir_deref_instr_get_variable(deref);\n"
        "            if (var != dist0 && (!dist1 || var != dist1))\n"
        "               continue;\n"
        "            b.cursor = nir_before_instr(instr);\n"
        "            uint32_t wrmask = nir_intrinsic_write_mask(intr);\n"
        "            unsigned offset = var == dist1 ? 4 : 0;\n"
        "            /* iterate over the store's writemask for components */\n"
        "            for (unsigned i = 0; i < nir->info.clip_distance_array_size; i++) {",
        "            nir_deref_instr *deref = nir_src_as_deref(intr->src[0]);\n"
        "            if (deref->deref_type != nir_deref_type_var)\n"
        "               continue;\n"
        "            nir_variable *var = nir_deref_instr_get_variable(deref);\n"
        "            if (var != dist0 && (!dist1 || var != dist1))\n"
        "               continue;\n"
        "            b.cursor = nir_before_instr(instr);\n"
        "            uint32_t wrmask = nir_intrinsic_write_mask(intr);\n"
        "            unsigned offset = var == dist1 ? 4 : 0;\n"
        "            /* iterate over the store's writemask for components */\n"
        "            for (unsigned i = 0; i < clip_cull; i++) {",
        "tgsi_to_nir lower_clipdistance_to_array skip already-lowered array derefs",
    )

    # 18. Align Freedreno reported video memory on Windows with KMD MsmMaxBoBytes() app softCap
    replace_once(
        fd_screen_c,
        "   if (!os_get_total_physical_memory(&system_memory))\n"
        "      return 0;",
        "   if (!os_get_total_physical_memory(&system_memory))\n"
        "      return 0;\n"
        "#ifdef _WIN32\n"
        "   /* Match Adreno740 KMD MsmMaxBoBytes() app-usable softCap (50% WDDM UMA spec\n"
        "    * minus 256 MiB protected DWM/system headroom reserve). */\n"
        "   uint64_t kmd_cap = system_memory / 2ull;\n"
        "   if (kmd_cap < (1536ull << 20))\n"
        "      kmd_cap = 1536ull << 20;\n"
        "   system_memory = kmd_cap - (256ull << 20);\n"
        "#endif",
        "freedreno_screen align Windows reported video memory with KMD app softCap",
    )

    print("ALL D3D11.1 + Video + SM5.0 + Edge MSAA + Direct2D + OpenResource + SWITCH/NIR + 120Hz Pipelining + Zero-StackOverflow patches applied cleanly!")


if __name__ == "__main__":
    main()
