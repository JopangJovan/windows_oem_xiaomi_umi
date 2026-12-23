/*
 * Adreno 740 Pure-DXVK WDDM D3D11 UMD — Direct Turnip Vulkan ICD Bootstrap
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Loads sibling vulkan_freedreno.dll (ARM64X) / vulkan_freedreno_x86.dll (x86)
 * directly with ZERO dependency on vulkan-1.dll or droidvm_vulkan.dll, pins the
 * ICD module for process lifetime (avoiding Mesa TLS teardown crashes in
 * ntdll!LdrUnloadDll), intercepts instance/device layer queries that raw ICDs
 * do not export, and configures persistent DXVK + Turnip shader cache dirs.
 */
#ifndef A740_VK_BOOTSTRAP_H
#define A740_VK_BOOTSTRAP_H

#include <windows.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Ensure DXVK_SHADER_CACHE_PATH and DXVK_LOG_LEVEL are initialized safely. */
void a740_ensure_shader_cache_env(void);

/* Load and pin sibling Turnip ICD and return our DXVK-safe GetInstanceProcAddr shim. */
PFN_vkGetInstanceProcAddr a740_vk_get_shim_gipa(void);

#ifdef __cplusplus
}
#endif

#endif /* A740_VK_BOOTSTRAP_H */
