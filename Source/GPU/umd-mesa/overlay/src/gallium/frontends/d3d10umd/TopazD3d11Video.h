/*
 * TopazD3d11Video.h - D3D11.1 Hardware Video Decoder & Video Processor DDI
 * backed by SM8550 Iris v3 VPU (\\.\QcomIris / WinQcomIris.sys).
 *
 * Wired into d3d11.dll via D3D10DDIARG_CREATEDEVICE::ppfnRetrieveSubObject
 * for SubDeviceID == D3D11_1DDI_VIDEO_FUNCTIONS (2).
 */
#pragma once

#include "DriverIncludes.h"

HRESULT APIENTRY TopazRetrieveSubObject(
   D3D10DDI_HDEVICE hDevice,
   UINT32 SubDeviceID,
   SIZE_T ParamSize,
   void *pParams,
   SIZE_T OutputParamSize,
   void *pOutputParamsBuffer);

void TopazFillVideoDeviceFuncs(D3D11_1DDI_VIDEODEVICEFUNCS *v);
