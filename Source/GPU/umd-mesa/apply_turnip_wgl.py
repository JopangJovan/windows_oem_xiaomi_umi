#!/usr/bin/env python3
r"""
apply_turnip_wgl.py - Wire native Mesa Turnip Vulkan 1.3 (vulkan_freedreno.dll +
freedreno_icd.aarch64.json over MSM KMD escapes + Win32 WSI) and native Freedreno
OpenGL 4.6 WGL ICD (adreno740_ogl.dll + libglapi.dll) on Windows ARM64.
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

    # 1. src/vulkan/runtime/meson.build: compile vk_drm_syncobj.c on Windows for Turnip MSM
    vk_rt_meson = root / "src/vulkan/runtime/meson.build"
    replace_once(
        vk_rt_meson,
        "if dep_libdrm.found()\n"
        "  vulkan_lite_runtime_files += files('vk_drm_syncobj.c')\n"
        "  vulkan_lite_runtime_deps += dep_libdrm\n"
        "endif",
        "if dep_libdrm.found() or (host_machine.system() == 'windows' and with_freedreno_vk)\n"
        "  vulkan_lite_runtime_files += files('vk_drm_syncobj.c')\n"
        "  vulkan_lite_runtime_deps += dep_libdrm\n"
        "endif",
        "enable vk_drm_syncobj.c on Windows Turnip",
    )

    # 2. src/freedreno/vulkan/meson.build: Win32 WSI, libfreedreno_drm, vulkan_api_def, DLL naming
    tu_meson = root / "src/freedreno/vulkan/meson.build"
    replace_once(
        tu_meson,
        "if system_has_kms_drm and not with_platform_android\n"
        "  tu_wsi = true\n"
        "endif",
        "if system_has_kms_drm and not with_platform_android\n"
        "  tu_wsi = true\n"
        "endif\n\n"
        "if with_platform_windows\n"
        "  tu_wsi = true\n"
        "  tu_flags += '-DVK_USE_PLATFORM_WIN32_KHR'\n"
        "  tu_link_with += libfreedreno_drm\n"
        "  tu_deps += [dep_ws2_32, cc.find_library('gdi32'), cc.find_library('ole32')]\n"
        "endif",
        "enable Win32 WSI + libfreedreno_drm for Turnip",
    )
    replace_once(
        tu_meson,
        "libvulkan_freedreno = shared_library(\n"
        "  'vulkan_freedreno',\n"
        "  [libtu_files, tu_entrypoints, tu_tracepoints, freedreno_xml_header_files, sha1_h, u_format_pack_h],\n",
        "libvulkan_freedreno = shared_library(\n"
        "  'vulkan_freedreno',\n"
        "  [libtu_files, tu_entrypoints, tu_tracepoints, freedreno_xml_header_files, sha1_h, u_format_pack_h],\n"
        "  vs_module_defs : with_platform_windows ? vulkan_api_def : [],\n"
        "  name_prefix : with_platform_windows ? '' : [],\n",
        "export Vulkan ICD symbols via vulkan_api_def and emit vulkan_freedreno.dll",
    )
    replace_once(
        tu_meson,
        "  link_args : [vulkan_icd_link_args, ld_args_bsymbolic, ld_args_gc_sections, ld_args_build_id],\n",
        "  link_args : with_platform_windows ? [vulkan_icd_link_args, ld_args_bsymbolic] : [vulkan_icd_link_args, ld_args_bsymbolic, ld_args_gc_sections, ld_args_build_id],\n",
        "disable --gc-sections on Windows COFF so lld keeps weak-referenced Turnip entrypoints",
    )
    replace_once(
        tu_meson,
        "    '--api-version', '1.1', '--xml', '@INPUT1@',\n"
        "    '--lib-path', join_paths(get_option('prefix'), get_option('libdir'),\n"
        "                             'libvulkan_freedreno.so'),\n",
        "    '--api-version', '1.3', '--xml', '@INPUT1@',\n"
        "    '--lib-path', with_platform_windows ? 'vulkan_freedreno.dll' : join_paths(get_option('prefix'), get_option('libdir'), 'libvulkan_freedreno.so'),\n",
        "freedreno_icd json Windows DLL path + Vulkan 1.3 API version",
    )

    # 3. src/freedreno/vulkan/tu_wsi.h & tu_wsi.cc: Win32 WSI support
    tu_wsi_h = root / "src/freedreno/vulkan/tu_wsi.h"
    replace_once(
        tu_wsi_h,
        "#if defined(VK_USE_PLATFORM_WAYLAND_KHR) || \\\n"
        "    defined(VK_USE_PLATFORM_XCB_KHR) || \\\n"
        "    defined(VK_USE_PLATFORM_XLIB_KHR) || \\\n"
        "    defined(VK_USE_PLATFORM_DISPLAY_KHR)\n"
        "#define TU_USE_WSI_PLATFORM\n"
        "#endif",
        "#if defined(VK_USE_PLATFORM_WAYLAND_KHR) || \\\n"
        "    defined(VK_USE_PLATFORM_XCB_KHR) || \\\n"
        "    defined(VK_USE_PLATFORM_XLIB_KHR) || \\\n"
        "    defined(VK_USE_PLATFORM_DISPLAY_KHR) || \\\n"
        "    defined(VK_USE_PLATFORM_WIN32_KHR)\n"
        "#define TU_USE_WSI_PLATFORM\n"
        "#endif",
        "define TU_USE_WSI_PLATFORM on Win32",
    )
    tu_wsi_cc = root / "src/freedreno/vulkan/tu_wsi.cc"
    replace_once(
        tu_wsi_cc,
        "#include \"wsi_common_drm.h\"\n",
        "#ifndef _WIN32\n#include \"wsi_common_drm.h\"\n#endif\n",
        "guard wsi_common_drm.h on Win32",
    )
    replace_once(
        tu_wsi_cc,
        "static bool\n"
        "tu_wsi_can_present_on_device(VkPhysicalDevice physicalDevice, int fd)\n"
        "{\n"
        "   VK_FROM_HANDLE(tu_physical_device, pdevice, physicalDevice);\n\n"
        "   return wsi_common_drm_devices_equal(fd, pdevice->local_fd);\n"
        "}",
        "#ifndef _WIN32\n"
        "static bool\n"
        "tu_wsi_can_present_on_device(VkPhysicalDevice physicalDevice, int fd)\n"
        "{\n"
        "   VK_FROM_HANDLE(tu_physical_device, pdevice, physicalDevice);\n\n"
        "   return wsi_common_drm_devices_equal(fd, pdevice->local_fd);\n"
        "}\n"
        "#endif",
        "guard tu_wsi_can_present_on_device on Win32",
    )
    replace_once(
        tu_wsi_cc,
        "   physical_device->wsi_device.supports_modifiers = true;\n"
        "   physical_device->wsi_device.can_present_on_device =\n"
        "      tu_wsi_can_present_on_device;",
        "#ifdef _WIN32\n"
        "   physical_device->wsi_device.supports_modifiers = false;\n"
        "#else\n"
        "   physical_device->wsi_device.supports_modifiers = true;\n"
        "   physical_device->wsi_device.can_present_on_device =\n"
        "      tu_wsi_can_present_on_device;\n"
        "#endif",
        "configure Win32 GDI/DIB swapchain WSI cleanly",
    )

    # 4. src/freedreno/vulkan/tu_device.cc: expose KHR_win32_surface + fd_wddm_close
    tu_dev_cc = root / "src/freedreno/vulkan/tu_device.cc"
    replace_once(
        tu_dev_cc,
        "#ifdef VK_USE_PLATFORM_XLIB_KHR\n"
        "   .KHR_xlib_surface                    = true,\n"
        "#endif",
        "#ifdef VK_USE_PLATFORM_XLIB_KHR\n"
        "   .KHR_xlib_surface                    = true,\n"
        "#endif\n"
        "#ifdef VK_USE_PLATFORM_WIN32_KHR\n"
        "   .KHR_win32_surface                   = true,\n"
        "#endif",
        "expose VK_KHR_win32_surface",
    )
    replace_once(
        tu_dev_cc,
        "   close(device->local_fd);",
        "#ifdef FD_WDDM\n   fd_wddm_close(device->local_fd);\n#else\n   close(device->local_fd);\n#endif",
        "use fd_wddm_close for physical_device->local_fd on WDDM",
    )

    # 4b. src/util/libdrm.h: expose real <xf86drm.h> declarations under FD_WDDM!
    # Without HAVE_LIBDRM or FD_WDDM, Mesa's util/libdrm.h defines stub `drmGetVersion(fd) { return NULL; }`,
    # causing Clang to dead-code-eliminate tu_enumerate_devices() into unconditional VK_ERROR_INCOMPATIBLE_DRIVER!
    util_libdrm_h = root / "src/util/libdrm.h"
    if util_libdrm_h.is_file():
        libdrm_txt = util_libdrm_h.read_text(encoding="utf-8")
        if "#ifdef HAVE_LIBDRM\n" in libdrm_txt and "defined(FD_WDDM)" not in libdrm_txt:
            util_libdrm_h.write_text(
                libdrm_txt.replace("#ifdef HAVE_LIBDRM\n", "#if defined(HAVE_LIBDRM) || defined(FD_WDDM)\n", 1),
                encoding="utf-8",
            )
            print("[OK] src/util/libdrm.h: enabled real <xf86drm.h> under FD_WDDM (fixes Turnip drmGetVersion NULL stub)")

    # 5. src/freedreno/vulkan/tu_knl.cc: enumerate Adreno 740 via fd_wddm_open_kmt() on Windows
    tu_knl_cc = root / "src/freedreno/vulkan/tu_knl.cc"
    replace_once(
        tu_knl_cc,
        "VkResult\n"
        "tu_enumerate_devices(struct vk_instance *vk_instance)\n"
        "{\n"
        "#ifdef TU_HAS_KGSL",
        "VkResult\n"
        "tu_enumerate_devices(struct vk_instance *vk_instance)\n"
        "{\n"
        "#if defined(FD_WDDM) && defined(TU_HAS_MSM)\n"
        "   struct tu_instance *instance =\n"
        "      container_of(vk_instance, struct tu_instance, vk);\n"
        "   int fd = fd_wddm_open_kmt();\n"
        "   if (fd < 0)\n"
        "      return VK_ERROR_INCOMPATIBLE_DRIVER;\n"
        "   drmVersionPtr version = drmGetVersion(fd);\n"
        "   if (!version) {\n"
        "      fd_wddm_close(fd);\n"
        "      return VK_ERROR_INCOMPATIBLE_DRIVER;\n"
        "   }\n"
        "   struct tu_physical_device *device = NULL;\n"
        "   VkResult result = VK_ERROR_INCOMPATIBLE_DRIVER;\n"
        "   if (strcmp(version->name, \"msm\") == 0)\n"
        "      result = tu_knl_drm_msm_load(instance, fd, version, &device);\n"
        "   drmFreeVersion(version);\n"
        "   if (result != VK_SUCCESS) {\n"
        "      fd_wddm_close(fd);\n"
        "      vk_free(&instance->vk.alloc, device);\n"
        "      return result;\n"
        "   }\n"
        "   device->master_fd = -1;\n"
        "   device->kgsl_dma_fd = -1;\n"
        "   device->has_master = false;\n"
        "   device->has_local = false;\n"
        "   snprintf(device->fd_path, ARRAY_SIZE(device->fd_path), \"wddm://adreno740\");\n"
        "   result = tu_physical_device_init(device, instance);\n"
        "   if (result != VK_SUCCESS) {\n"
        "      fd_wddm_close(fd);\n"
        "      vk_free(&instance->vk.alloc, device);\n"
        "      return result;\n"
        "   }\n"
        "   list_addtail(&device->vk.link, &instance->vk.physical_devices.list);\n"
        "   return VK_SUCCESS;\n"
        "#elif defined(TU_HAS_KGSL)",
        "enumerate Adreno 740 via fd_wddm_open_kmt() on Windows",
    )
    replace_once(
        tu_knl_cc,
        "   struct stat st;\n\n"
        "   if (stat(primary_path, &st) == 0) {",
        "#ifdef FD_WDDM\n"
        "   device->has_master = false;\n"
        "   device->has_local = false;\n"
        "#else\n"
        "   struct stat st;\n\n"
        "   if (stat(primary_path, &st) == 0) {",
        "guard POSIX stat/major/minor in tu_physical_device_try_create",
    )
    replace_once(
        tu_knl_cc,
        "      result = vk_errorf(instance, VK_ERROR_INITIALIZATION_FAILED,\n"
        "                         \"failed to stat DRM render node %s\", path);\n"
        "      goto out;\n"
        "   }",
        "      result = vk_errorf(instance, VK_ERROR_INITIALIZATION_FAILED,\n"
        "                         \"failed to stat DRM render node %s\", path);\n"
        "      goto out;\n"
        "   }\n"
        "#endif",
        "close FD_WDDM guard around stat/major/minor",
    )

    # 6. src/freedreno/vulkan/tu_knl_drm_msm.cc: fd_wddm_open_kmt + fix timeline sync_types
    tu_msm_cc = root / "src/freedreno/vulkan/tu_knl_drm_msm.cc"
    replace_once(
        tu_msm_cc,
        "   int fd = open(dev->physical_device->fd_path, O_RDWR | O_CLOEXEC);",
        "#ifdef FD_WDDM\n   int fd = fd_wddm_open_kmt();\n#else\n   int fd = open(dev->physical_device->fd_path, O_RDWR | O_CLOEXEC);\n#endif",
        "msm_device_init open KMT device channel on Windows",
    )
    replace_once(
        tu_msm_cc,
        "static void\n"
        "msm_device_finish(struct tu_device *dev)\n"
        "{\n"
        "   close(dev->fd);\n"
        "}",
        "static void\n"
        "msm_device_finish(struct tu_device *dev)\n"
        "{\n"
        "#ifdef FD_WDDM\n"
        "   fd_wddm_close(dev->fd);\n"
        "#else\n"
        "   close(dev->fd);\n"
        "#endif\n"
        "}",
        "msm_device_finish close KMT device channel on Windows",
    )
    replace_once(
        tu_msm_cc,
        "   device->syncobj_type = vk_drm_syncobj_get_type(fd);\n"
        "   /* we don't support DRM_CAP_SYNCOBJ_TIMELINE, but drm-shim does */\n"
        "   if (!(device->syncobj_type.features & VK_SYNC_FEATURE_TIMELINE))\n"
        "      device->timeline_type = vk_sync_timeline_get_type(&tu_timeline_sync_type);\n\n"
        "   device->sync_types[0] = &device->syncobj_type;\n"
        "   device->sync_types[1] = &device->timeline_type.sync;\n"
        "   device->sync_types[2] = NULL;",
        "   device->syncobj_type = vk_drm_syncobj_get_type(fd);\n"
        "   device->sync_types[0] = &device->syncobj_type;\n"
        "   if (!(device->syncobj_type.features & VK_SYNC_FEATURE_TIMELINE)) {\n"
        "      device->timeline_type = vk_sync_timeline_get_type(&tu_timeline_sync_type);\n"
        "      device->sync_types[1] = &device->timeline_type.sync;\n"
        "      device->sync_types[2] = NULL;\n"
        "   } else {\n"
        "      device->sync_types[1] = NULL;\n"
        "   }",
        "fix sync_types[1] when kernel supports native DRM_CAP_SYNCOBJ_TIMELINE",
    )

    # 7. src/gallium/targets/wgl/meson.build: wire driver_freedreno for native OpenGL 4.6 WGL ICD
    wgl_meson = root / "src/gallium/targets/wgl/meson.build"
    replace_once(
        wgl_meson,
        "  dependencies : [\n"
        "    dep_ws2_32, idep_nir, idep_mesautil, driver_swrast,\n"
        "    driver_d3d12, driver_zink, driver_virgl, winsys_d3d12_wgl\n"
        "  ],",
        "  c_args : with_gallium_freedreno ? ['-DGALLIUM_FREEDRENO'] : [],\n"
        "  dependencies : [\n"
        "    dep_ws2_32, idep_nir, idep_mesautil, driver_swrast,\n"
        "    driver_d3d12, driver_zink, driver_virgl, driver_freedreno, winsys_d3d12_wgl\n"
        "  ],",
        "link driver_freedreno into WGL OpenGL ICD",
    )

    # 8. src/freedreno/vulkan/tu_cs_breadcrumbs.cc: guard POSIX UDP debug thread on _WIN32
    tu_bc = root / "src/freedreno/vulkan/tu_cs_breadcrumbs.cc"
    if tu_bc.is_file() and "#ifdef _WIN32" not in tu_bc.read_text():
        tu_bc.write_text(
            "/* Copyright © 2022 Igalia S.L. - SPDX-License-Identifier: MIT */\n"
            "#ifdef _WIN32\n"
            "#include \"tu_cs.h\"\n"
            "#include \"tu_device.h\"\n"
            "void tu_breadcrumbs_init(struct tu_device *device) { device->breadcrumbs_ctx = NULL; }\n"
            "void tu_breadcrumbs_finish(struct tu_device *device) { (void)device; }\n"
            "void tu_cs_emit_sync_breadcrumb(struct tu_cs *cs, uint8_t opcode, uint16_t cnt) { (void)cs; (void)opcode; (void)cnt; }\n"
            "#else\n"
            + tu_bc.read_text()
            + "\n#endif\n"
        )
        print("OK: tu_cs_breadcrumbs.cc _WIN32 guard")

    # 9. src/vulkan/runtime/vk_image.h: expose drm_format_mod when FD_WDDM is enabled
    vk_img_h = root / "src/vulkan/runtime/vk_image.h"
    replace_once(
        vk_img_h,
        "#if DETECT_OS_LINUX || DETECT_OS_BSD\n"
        "   /* VK_EXT_drm_format_modifier",
        "#if DETECT_OS_LINUX || DETECT_OS_BSD || defined(FD_WDDM)\n"
        "   /* VK_EXT_drm_format_modifier",
        "enable vk_image.drm_format_mod on FD_WDDM",
    )

    # 10. src/freedreno/vulkan/tu_knl.cc: tu_bo_unmap avoid MAP_FIXED on Windows
    replace_once(
        tu_knl_cc,
        "   if (reserve) {\n"
        "      void *map = mmap(bo->map, bo->size, PROT_NONE,\n"
        "                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);\n"
        "      if (map == MAP_FAILED)\n"
        "         return vk_errorf(dev, VK_ERROR_MEMORY_MAP_FAILED,\n"
        "                          \"Failed to replace mapping with reserved memory\");\n"
        "   } else {\n"
        "      munmap(bo->map, bo->size);\n"
        "   }",
        "#ifdef FD_WDDM\n"
        "   (void)reserve;\n"
        "   munmap(bo->map, bo->size);\n"
        "#else\n"
        "   if (reserve) {\n"
        "      void *map = mmap(bo->map, bo->size, PROT_NONE,\n"
        "                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);\n"
        "      if (map == MAP_FAILED)\n"
        "         return vk_errorf(dev, VK_ERROR_MEMORY_MAP_FAILED,\n"
        "                          \"Failed to replace mapping with reserved memory\");\n"
        "   } else {\n"
        "      munmap(bo->map, bo->size);\n"
        "   }\n"
        "#endif",
        "tu_bo_unmap use munmap on FD_WDDM",
    )

    # 11. src/freedreno/vulkan/tu_shader.cc: pipeline_mutex is mtx_t (not pthread_mutex_t on Win32)
    tu_sh_cc = root / "src/freedreno/vulkan/tu_shader.cc"
    if tu_sh_cc.is_file():
        s = tu_sh_cc.read_text()
        s2 = s.replace("pthread_mutex_lock(&dev->pipeline_mutex)", "mtx_lock(&dev->pipeline_mutex)") \
              .replace("pthread_mutex_unlock(&dev->pipeline_mutex)", "mtx_unlock(&dev->pipeline_mutex)")
        if s2 != s:
            tu_sh_cc.write_text(s2)
            print("OK: tu_shader.cc pipeline_mutex -> mtx_lock/mtx_unlock")

    # 12. src/compiler/nir/nir_opt_varyings.c: prevent Clang from inlining 70KB+ pass helpers into nir_opt_varyings
    nov_c = root / "src/compiler/nir/nir_opt_varyings.c"
    if nov_c.is_file():
        s = nov_c.read_text()
        changed = False
        for fn in (
            "static bool\ntry_move_postdominator(",
            "static bool\nbackward_inter_shader_code_motion(",
            "static void\ncompact_varyings(",
            "static void\ndeduplicate_outputs(",
            "static void\npropagate_uniform_expressions(",
        ):
            if fn in s and ("__attribute__((noinline)) " + fn) not in s:
                s = s.replace(fn, "__attribute__((noinline)) " + fn, 1)
                changed = True
        if changed:
            nov_c.write_text(s)
            print("OK: nir_opt_varyings.c noinline pass helpers (prevents 72KB combined stack frame)")
        replace_once(
            nov_c,
            "   nir_intrinsic_instr *loads[NUM_SCALAR_SLOTS*8];\n",
            "   nir_intrinsic_instr **loads = malloc(sizeof(*loads) * NUM_SCALAR_SLOTS * 8);\n"
            "   if (!loads)\n"
            "      return false;\n",
            "heap-allocate 57KB loads array off stack in try_move_postdominator",
        )
        replace_once(
            nov_c,
            "      if (block != store->instr.block)\n"
            "         return false;\n",
            "      if (block != store->instr.block) {\n"
            "         free(loads);\n"
            "         return false;\n"
            "      }\n",
            "free loads on block mismatch return in try_move_postdominator",
        )
        replace_once(
            nov_c,
            "        !(nir_op_infos[postdom->op].output_type & nir_type_float)))\n"
            "      return false;\n",
            "        !(nir_op_infos[postdom->op].output_type & nir_type_float))) {\n"
            "      free(loads);\n"
            "      return false;\n"
            "   }\n",
            "free loads on non-float convergent return in try_move_postdominator",
        )
        replace_once(
            nov_c,
            "   *progress |= nir_progress_producer | nir_progress_consumer;\n"
            "   return true;\n",
            "   *progress |= nir_progress_producer | nir_progress_consumer;\n"
            "   free(loads);\n"
            "   return true;\n",
            "free loads on success return in try_move_postdominator",
        )
        replace_once(
            nov_c,
            "   struct {\n"
            "      nir_def *def;\n"
            "      nir_intrinsic_instr *first_load;\n"
            "   } movable_loads[NUM_SCALAR_SLOTS];\n",
            "   struct {\n"
            "      nir_def *def;\n"
            "      nir_intrinsic_instr *first_load;\n"
            "   } *movable_loads = calloc(NUM_SCALAR_SLOTS, sizeof(*movable_loads));\n"
            "   if (!movable_loads)\n"
            "      return false;\n",
            "heap-allocate 64KB movable_loads off stack in backward_inter_shader_code_motion",
        )
        replace_once(
            nov_c,
            "      assert(num_movable_loads < ARRAY_SIZE(movable_loads));\n",
            "      assert(num_movable_loads < NUM_SCALAR_SLOTS);\n",
            "fix ARRAY_SIZE(movable_loads) after heap allocation",
        )
        replace_once(
            nov_c,
            "   if (!num_movable_loads)\n"
            "      return false;\n",
            "   if (!num_movable_loads) {\n"
            "      free(movable_loads);\n"
            "      return false;\n"
            "   }\n",
            "free movable_loads on early return",
        )
        replace_once(
            nov_c,
            "            ralloc_free(postdom_state);\n"
            "            return true;\n"
            "         }\n\n"
            "         movable_postdom->pass_flags |= FLAG_POST_DOMINATOR_PROCESSED;\n"
            "      }\n"
            "   }\n\n"
            "   ralloc_free(postdom_state);\n"
            "   return false;\n",
            "            ralloc_free(postdom_state);\n"
            "            free(movable_loads);\n"
            "            return true;\n"
            "         }\n\n"
            "         movable_postdom->pass_flags |= FLAG_POST_DOMINATOR_PROCESSED;\n"
            "      }\n"
            "   }\n\n"
            "   ralloc_free(postdom_state);\n"
            "   free(movable_loads);\n"
            "   return false;\n",
            "free movable_loads on all exit paths of backward_inter_shader_code_motion",
        )

    # 13. OpenGL 4.6 Zero-Copy DXGI Flip-Model Present (Microsoft standard dxgi_framebuffer + Freedreno WIN32_HANDLE import)
    wgl_c = root / "src/gallium/targets/wgl/wgl.c"
    replace_once(
        wgl_c,
        "#ifdef GALLIUM_VIRGL \n"
        "   if(use_virgl) {\n"
        "      return wgl_create_dxgi_framebuffer(screen, hWnd, iPixelFormat);\n"
        "   }\n"
        "#endif",
        "#ifdef GALLIUM_FREEDRENO\n"
        "   if (use_freedreno) {\n"
        "      return wgl_create_dxgi_framebuffer(screen, hWnd, iPixelFormat);\n"
        "   }\n"
        "#endif\n"
        "#ifdef GALLIUM_VIRGL \n"
        "   if(use_virgl) {\n"
        "      return wgl_create_dxgi_framebuffer(screen, hWnd, iPixelFormat);\n"
        "   }\n"
        "#endif",
        "enable Microsoft standard DXGI flip-model framebuffer for Freedreno OpenGL 4.6",
    )

    dxgi_fb = root / "src/gallium/targets/wgl/dxgi_framebuffer.cpp"
    replace_once(
        dxgi_fb,
        "   D3D11_TEXTURE2D_DESC textureDesc;\n",
        "   UINT swapchain_flags;\n"
        "   D3D11_TEXTURE2D_DESC textureDesc;\n",
        "track swapchain_flags in wgl_dxgi_framebuffer",
    )
    replace_once(
        dxgi_fb,
        "      HRESULT hr = createDeviceAndSwapchain(\n"
        "         NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_DEBUG,\n"
        "         FeatureLevels, _countof(FeatureLevels), D3D11_SDK_VERSION, &desc,\n"
        "         &fb->swapchain, &fb->device, NULL, &fb->context);\n",
        "      fb->swapchain_flags = desc.Flags;\n"
        "      HRESULT hr = createDeviceAndSwapchain(\n"
        "         NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0,\n"
        "         FeatureLevels, _countof(FeatureLevels), D3D11_SDK_VERSION, &desc,\n"
        "         &fb->swapchain, &fb->device, NULL, &fb->context);\n"
        "      if (FAILED(hr) && desc.Flags) {\n"
        "         desc.Flags = 0;\n"
        "         fb->swapchain_flags = 0;\n"
        "         hr = createDeviceAndSwapchain(\n"
        "            NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0,\n"
        "            FeatureLevels, _countof(FeatureLevels), D3D11_SDK_VERSION, &desc,\n"
        "            &fb->swapchain, &fb->device, NULL, &fb->context);\n"
        "      }\n",
        "remove D3D11_CREATE_DEVICE_DEBUG and fallback cleanly if ALLOW_TEARING unsupported",
    )
    replace_once(
        dxgi_fb,
        "      if (FAILED(fb->swapchain->ResizeBuffers(\n"
        "             2, desc.BufferDesc.Width, desc.BufferDesc.Height,\n"
        "             desc.BufferDesc.Format, desc.Flags))) {\n",
        "      if (FAILED(fb->swapchain->ResizeBuffers(\n"
        "             NUM_BUFFERS, desc.BufferDesc.Width, desc.BufferDesc.Height,\n"
        "             desc.BufferDesc.Format, fb->swapchain_flags))) {\n",
        "use actual swapchain_flags on ResizeBuffers",
    )
    replace_once(
        dxgi_fb,
        "   return S_OK == fb->swapchain->Present(\n"
        "                     0, interval < 1 ? DXGI_PRESENT_ALLOW_TEARING : 0);\n",
        "   UINT sync_int = interval > 0 ? (UINT)interval : 0u;\n"
        "   UINT pflags = (sync_int == 0 && (fb->swapchain_flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING))\n"
        "      ? DXGI_PRESENT_ALLOW_TEARING : 0u;\n"
        "   HRESULT hr = fb->swapchain->Present(sync_int, pflags);\n"
        "   if (FAILED(hr) && pflags)\n"
        "      hr = fb->swapchain->Present(sync_int, 0);\n"
        "   return SUCCEEDED(hr);\n",
        "honor WGL swap interval + tearing fallback in DXGI Present",
    )
    replace_once(
        dxgi_fb,
        "   UINT index = statt;\n"
        "   if (fb->textures[index]) {\n",
        "   UINT index = statt;\n"
        "   if (index >= NUM_BUFFERS)\n"
        "      return NULL;\n"
        "   if (fb->textures[index]) {\n",
        "bounds-check attachment index in wgl_dxgi_framebuffer_get_resource",
    )
    replace_once(
        dxgi_fb,
        "   struct pipe_resource *texture =\n"
        "      fb->screen->resource_from_handle(fb->screen, nullptr, &whandle, 0);\n",
        "   struct pipe_resource tmpl;\n"
        "   memset(&tmpl, 0, sizeof(tmpl));\n"
        "   tmpl.target = PIPE_TEXTURE_2D;\n"
        "   tmpl.format = fb->pformat;\n"
        "   tmpl.width0 = fb->textureDesc.Width;\n"
        "   tmpl.height0 = fb->textureDesc.Height;\n"
        "   tmpl.depth0 = 1;\n"
        "   tmpl.array_size = 1;\n"
        "   tmpl.last_level = 0;\n"
        "   tmpl.bind = PIPE_BIND_RENDER_TARGET | PIPE_BIND_SAMPLER_VIEW | PIPE_BIND_LINEAR | PIPE_BIND_SHARED;\n"
        "   struct pipe_resource *texture =\n"
        "      fb->screen->resource_from_handle(fb->screen, &tmpl, &whandle, 0);\n",
        "pass valid pipe_resource template to freedreno resource_from_handle",
    )

    fd_res_c = root / "src/gallium/drivers/freedreno/freedreno_resource.c"
    replace_once(
        fd_res_c,
        "   struct fd_bo *bo = fd_screen_bo_from_handle(pscreen, handle);\n",
        "#ifdef FD_WDDM\n"
        "   struct winsys_handle wddm_handle = *handle;\n"
        "   if (wddm_handle.type == WINSYS_HANDLE_TYPE_WIN32_HANDLE) {\n"
        "      unsigned bo_name = 0, bo_off = 0, bo_pitch = 0, bo_size = 0;\n"
        "      if (fd_wddm_open_shared_handle(fd_device_fd(screen->dev), wddm_handle.handle,\n"
        "                                     &bo_name, &bo_off, &bo_pitch, &bo_size) != 0 || bo_name == 0)\n"
        "         goto fail;\n"
        "      wddm_handle.type = WINSYS_HANDLE_TYPE_SHARED;\n"
        "      wddm_handle.handle = (HANDLE)(uintptr_t)bo_name;\n"
        "      wddm_handle.stride = bo_pitch;\n"
        "      wddm_handle.offset = bo_off;\n"
        "      handle = &wddm_handle;\n"
        "   }\n"
        "#endif\n"
        "   struct fd_bo *bo = fd_screen_bo_from_handle(pscreen, handle);\n",
        "import D3D11/DXGI WIN32 shared handle via D3DKMTOpenResource -> KMD GEM flink",
    )

    # 14. Vulkan 1.3 Turnip Zero-Copy DXGI Flip-Model WSI (shared KMD GEM BO import + GPU DMA + DXGI Flip-Model)
    replace_once(
        tu_msm_cc,
        "static VkResult\n"
        "msm_bo_init_dmabuf(struct tu_device *dev,\n"
        "                   struct tu_bo **out_bo,\n"
        "                   uint64_t size,\n"
        "                   int prime_fd)\n"
        "{\n"
        "   /* lseek() to get the real size */\n"
        "   off_t real_size = lseek(prime_fd, 0, SEEK_END);\n"
        "   lseek(prime_fd, 0, SEEK_SET);\n"
        "   if (real_size < 0 || (uint64_t) real_size < size)\n"
        "      return vk_error(dev, VK_ERROR_INVALID_EXTERNAL_HANDLE);\n\n"
        "   /* iova allocation needs to consider the object's *real* size: */\n"
        "   size = real_size;\n\n"
        "   /* Importing the same dmabuf several times would yield the same\n"
        "    * gem_handle. Thus there could be a race when destroying\n"
        "    * BO and importing the same dmabuf from different threads.\n"
        "    * We must not permit the creation of dmabuf BO and its release\n"
        "    * to happen in parallel.\n"
        "    */\n"
        "   u_rwlock_wrlock(&dev->dma_bo_lock);\n"
        "   msm_vma_lock(dev);\n\n"
        "   uint32_t gem_handle;\n"
        "   int ret = drmPrimeFDToHandle(dev->fd, prime_fd,\n"
        "                                &gem_handle);\n",
        "static VkResult\n"
        "msm_bo_init_dmabuf(struct tu_device *dev,\n"
        "                   struct tu_bo **out_bo,\n"
        "                   uint64_t size,\n"
        "                   int prime_fd)\n"
        "{\n"
        "   uint32_t gem_handle = 0;\n"
        "#ifdef FD_WDDM\n"
        "   uint32_t gem_name = ((uint32_t)prime_fd & 0x40000000u)\n"
        "                          ? ((uint32_t)prime_fd & 0x3fffffffu)\n"
        "                          : (uint32_t)prime_fd;\n"
        "   if (gem_name == 0)\n"
        "      return vk_error(dev, VK_ERROR_INVALID_EXTERNAL_HANDLE);\n\n"
        "   u_rwlock_wrlock(&dev->dma_bo_lock);\n"
        "   msm_vma_lock(dev);\n\n"
        "   struct drm_gem_open open_arg = {};\n"
        "   open_arg.name = gem_name;\n"
        "   if (drmIoctl(dev->fd, DRM_IOCTL_GEM_OPEN, &open_arg) != 0 ||\n"
        "       open_arg.handle == 0) {\n"
        "      msm_vma_unlock(dev);\n"
        "      u_rwlock_wrunlock(&dev->dma_bo_lock);\n"
        "      return vk_error(dev, VK_ERROR_INVALID_EXTERNAL_HANDLE);\n"
        "   }\n"
        "   gem_handle = open_arg.handle;\n"
        "   struct tu_bo *check_bo = tu_device_lookup_bo(dev, gem_handle);\n"
        "   if (!check_bo || open_arg.size == 0 || open_arg.size < size) {\n"
        "      bool in_zombie = false;\n"
        "      if (dev->physical_device->has_set_iova) {\n"
        "         struct tu_zombie_vma *zvma;\n"
        "         u_vector_foreach (zvma, &dev->zombie_vmas) {\n"
        "            if (zvma->gem_handle == gem_handle) {\n"
        "               in_zombie = true;\n"
        "               break;\n"
        "            }\n"
        "         }\n"
        "      }\n"
        "      if ((!check_bo || check_bo->refcnt == 0) && !in_zombie)\n"
        "         tu_gem_close(dev, gem_handle);\n"
        "      msm_vma_unlock(dev);\n"
        "      u_rwlock_wrunlock(&dev->dma_bo_lock);\n"
        "      return vk_error(dev, VK_ERROR_INVALID_EXTERNAL_HANDLE);\n"
        "   }\n"
        "   if (check_bo->refcnt == 0 && dev->physical_device->has_set_iova) {\n"
        "      struct tu_zombie_vma *zvma;\n"
        "      u_vector_foreach (zvma, &dev->zombie_vmas) {\n"
        "         if (zvma->gem_handle == gem_handle) {\n"
        "            if (dev->queues[0] && dev->queue_count[0] > 0 && zvma->fence > 0)\n"
        "               tu_wait_fence(dev, dev->queues[0]->msm_queue_id, zvma->fence, 3000000000);\n"
        "            struct drm_msm_gem_info zreq = {};\n"
        "            zreq.handle = gem_handle;\n"
        "            zreq.info = MSM_INFO_SET_IOVA;\n"
        "            zreq.value = 0;\n"
        "            drmCommandWriteRead(dev->fd, DRM_MSM_GEM_INFO, &zreq, sizeof(zreq));\n"
        "            if (zvma->iova && zvma->size)\n"
        "               util_vma_heap_free(&dev->vma, zvma->iova, zvma->size);\n"
        "            zvma->gem_handle = 0;\n"
        "         }\n"
        "      }\n"
        "   }\n"
        "   size = open_arg.size;\n"
        "   int ret = 0;\n"
        "#else\n"
        "   /* lseek() to get the real size */\n"
        "   off_t real_size = lseek(prime_fd, 0, SEEK_END);\n"
        "   lseek(prime_fd, 0, SEEK_SET);\n"
        "   if (real_size < 0 || (uint64_t) real_size < size)\n"
        "      return vk_error(dev, VK_ERROR_INVALID_EXTERNAL_HANDLE);\n\n"
        "   /* iova allocation needs to consider the object's *real* size: */\n"
        "   size = real_size;\n\n"
        "   u_rwlock_wrlock(&dev->dma_bo_lock);\n"
        "   msm_vma_lock(dev);\n\n"
        "   int ret = drmPrimeFDToHandle(dev->fd, prime_fd, &gem_handle);\n"
        "#endif\n",
        "support WDDM KMD GEM flink import (raw KMT or 0x40000000|name) in Turnip msm_bo_init_dmabuf",
    )
    replace_once(
        tu_dev_cc,
        "      if (result == VK_SUCCESS) {\n"
        "         /* take ownership and close the fd */\n"
        "         close(fd_info->fd);\n"
        "      }",
        "      if (result == VK_SUCCESS) {\n"
        "#ifndef FD_WDDM\n"
        "         /* take ownership and close the fd */\n"
        "         close(fd_info->fd);\n"
        "#endif\n"
        "      }",
        "do not close WDDM GEM flink token in tu_AllocateMemory",
    )

    wsi_win32 = root / "src/vulkan/wsi/wsi_common_win32.cpp"
    replace_once(
        wsi_win32,
        "#include <dxgi1_4.h>\n"
        "#include <directx/d3d12.h>\n",
        "#include <dxgi1_4.h>\n"
        "#include <d3d11.h>\n"
        "#include <directx/d3d12.h>\n",
        "include d3d11.h in wsi_common_win32.cpp for DXGI flip-model zero-copy WSI",
    )
    replace_once(
        wsi_win32,
        "   struct {\n"
        "      ID3D12Resource *swapchain_res;\n"
        "   } dxgi;\n",
        "   struct {\n"
        "      ID3D12Resource *swapchain_res;\n"
        "   } dxgi;\n"
        "#ifdef FD_WDDM\n"
        "   struct {\n"
        "      ID3D11Texture2D *shared_tex;\n"
        "      uint32_t gem_name;\n"
        "   } d3d11;\n"
        "#endif\n",
        "add D3D11 shared surface handle to wsi_win32_image",
    )
    replace_once(
        wsi_win32,
        "   HWND wnd;\n"
        "   HDC chain_dc;\n",
        "   HWND wnd;\n"
        "   HDC chain_dc;\n"
        "#ifdef FD_WDDM\n"
        "   struct {\n"
        "      HMODULE d3d11_mod;\n"
        "      ID3D11Device *dev;\n"
        "      ID3D11DeviceContext *ctx;\n"
        "      IDXGISwapChain *sc;\n"
        "      UINT sc_flags;\n"
        "      D3D11_TEXTURE2D_DESC tex_desc;\n"
        "      uint32_t shared_pitch;\n"
        "      uint32_t shared_size;\n"
        "      bool active;\n"
        "   } d3d11;\n"
        "#endif\n",
        "add D3D11 DXGI flip-model swapchain state to wsi_win32_swapchain",
    )
    replace_once(
        wsi_win32,
        "static VkResult\n"
        "wsi_win32_image_init(VkDevice device_h,\n",
        "#ifdef FD_WDDM\n"
        "static const GUID WSI_IID_ID3D11Texture2D = {\n"
        "   0x6f15aaf2, 0xd208, 0x4e89, {0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c}\n"
        "};\n"
        "static const GUID WSI_IID_IDXGIResource = {\n"
        "   0x035f3ab4, 0x482e, 0x4e50, {0xb4, 0x1f, 0x8a, 0x7f, 0x8b, 0xd8, 0x96, 0x0b}\n"
        "};\n\n"
        "static bool\n"
        "wsi_win32_init_d3d11_dxgi(struct wsi_win32_swapchain *chain, HWND hwnd,\n"
        "                          VkExtent2D extent, uint32_t num_images)\n"
        "{\n"
        "   if (!hwnd || extent.width == 0 || extent.height == 0)\n"
        "      return false;\n"
        "   HMODULE mod = LoadLibraryA(\"d3d11.dll\");\n"
        "   if (!mod)\n"
        "      return false;\n"
        "   PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN pfnCreate =\n"
        "      (PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN)GetProcAddress(mod, \"D3D11CreateDeviceAndSwapChain\");\n"
        "   if (!pfnCreate) {\n"
        "      FreeLibrary(mod);\n"
        "      return false;\n"
        "   }\n"
        "   DXGI_SWAP_CHAIN_DESC desc;\n"
        "   memset(&desc, 0, sizeof(desc));\n"
        "   desc.BufferCount = num_images < 2 ? 2 : num_images;\n"
        "   desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;\n"
        "   desc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;\n"
        "   desc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;\n"
        "   desc.BufferDesc.Width = extent.width;\n"
        "   desc.BufferDesc.Height = extent.height;\n"
        "   desc.SampleDesc.Count = 1;\n"
        "   desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;\n"
        "   desc.Windowed = TRUE;\n"
        "   desc.OutputWindow = hwnd;\n"
        "   static const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };\n"
        "   HRESULT hr = pfnCreate(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0,\n"
        "                          levels, 2, D3D11_SDK_VERSION, &desc,\n"
        "                          &chain->d3d11.sc, &chain->d3d11.dev, NULL, &chain->d3d11.ctx);\n"
        "   if (FAILED(hr)) {\n"
        "      desc.Flags = 0;\n"
        "      hr = pfnCreate(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0,\n"
        "                     levels, 2, D3D11_SDK_VERSION, &desc,\n"
        "                     &chain->d3d11.sc, &chain->d3d11.dev, NULL, &chain->d3d11.ctx);\n"
        "   }\n"
        "   if (FAILED(hr) || !chain->d3d11.sc || !chain->d3d11.dev || !chain->d3d11.ctx) {\n"
        "      if (chain->d3d11.ctx) chain->d3d11.ctx->Release();\n"
        "      if (chain->d3d11.sc) chain->d3d11.sc->Release();\n"
        "      if (chain->d3d11.dev) chain->d3d11.dev->Release();\n"
        "      memset(&chain->d3d11, 0, sizeof(chain->d3d11));\n"
        "      FreeLibrary(mod);\n"
        "      return false;\n"
        "   }\n"
        "   chain->d3d11.d3d11_mod = mod;\n"
        "   chain->d3d11.sc_flags = desc.Flags;\n"
        "   memset(&chain->d3d11.tex_desc, 0, sizeof(chain->d3d11.tex_desc));\n"
        "   chain->d3d11.tex_desc.Width = extent.width;\n"
        "   chain->d3d11.tex_desc.Height = extent.height;\n"
        "   chain->d3d11.tex_desc.MipLevels = 1;\n"
        "   chain->d3d11.tex_desc.ArraySize = 1;\n"
        "   chain->d3d11.tex_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;\n"
        "   chain->d3d11.tex_desc.SampleDesc.Count = 1;\n"
        "   chain->d3d11.tex_desc.Usage = D3D11_USAGE_DEFAULT;\n"
        "   chain->d3d11.tex_desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;\n"
        "   chain->d3d11.tex_desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;\n\n"
        "   /* Probe one shared texture to learn exact KMD linear stride & size before wsi_create_image */\n"
        "   ID3D11Texture2D *probe = NULL;\n"
        "   unsigned bo = 0, off = 0, pitch = 0, sz = 0;\n"
        "   if (SUCCEEDED(chain->d3d11.dev->CreateTexture2D(&chain->d3d11.tex_desc, NULL, &probe)) && probe) {\n"
        "      IDXGIResource *dxres = NULL;\n"
        "      if (SUCCEEDED(probe->QueryInterface(WSI_IID_IDXGIResource, (void **)&dxres)) && dxres) {\n"
        "         HANDLE hShare = NULL;\n"
        "         if (SUCCEEDED(dxres->GetSharedHandle(&hShare)) && hShare)\n"
        "            fd_wddm_open_shared_handle(-1, hShare, &bo, &off, &pitch, &sz);\n"
        "         dxres->Release();\n"
        "      }\n"
        "      probe->Release();\n"
        "   }\n"
        "   if (bo == 0 || pitch < extent.width * 4u || sz < pitch * extent.height) {\n"
        "      chain->d3d11.ctx->Release();\n"
        "      chain->d3d11.sc->Release();\n"
        "      chain->d3d11.dev->Release();\n"
        "      FreeLibrary(mod);\n"
        "      memset(&chain->d3d11, 0, sizeof(chain->d3d11));\n"
        "      return false;\n"
        "   }\n"
        "   chain->d3d11.shared_pitch = pitch;\n"
        "   chain->d3d11.shared_size = sz;\n"
        "   chain->d3d11.active = true;\n"
        "   return true;\n"
        "}\n\n"
        "static VkResult\n"
        "wsi_create_wddm_buffer_image_mem(const struct wsi_swapchain *drv_chain,\n"
        "                                 const struct wsi_image_info *info,\n"
        "                                 struct wsi_image *image)\n"
        "{\n"
        "   struct wsi_win32_swapchain *chain = (struct wsi_win32_swapchain *)drv_chain;\n"
        "   struct wsi_win32_image *wimg = container_of(image, struct wsi_win32_image, base);\n"
        "   const struct wsi_device *wsi = drv_chain->wsi;\n\n"
        "   ID3D11Texture2D *stex = NULL;\n"
        "   unsigned bo = 0, off = 0, pitch = 0, sz = 0;\n"
        "   if (FAILED(chain->d3d11.dev->CreateTexture2D(&chain->d3d11.tex_desc, NULL, &stex)) || !stex)\n"
        "      return VK_ERROR_OUT_OF_DEVICE_MEMORY;\n"
        "   IDXGIResource *dxres = NULL;\n"
        "   if (SUCCEEDED(stex->QueryInterface(WSI_IID_IDXGIResource, (void **)&dxres)) && dxres) {\n"
        "      HANDLE hShare = NULL;\n"
        "      if (SUCCEEDED(dxres->GetSharedHandle(&hShare)) && hShare)\n"
        "         fd_wddm_open_shared_handle(-1, hShare, &bo, &off, &pitch, &sz);\n"
        "      dxres->Release();\n"
        "   }\n"
        "   if (bo == 0 || pitch != info->linear_stride || sz < info->linear_size) {\n"
        "      stex->Release();\n"
        "      return VK_ERROR_OUT_OF_DEVICE_MEMORY;\n"
        "   }\n"
        "   wimg->d3d11.shared_tex = stex;\n"
        "   wimg->d3d11.gem_name = bo;\n\n"
        "   const VkBufferCreateInfo buffer_info = {\n"
        "      VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0,\n"
        "      info->linear_size, VK_BUFFER_USAGE_TRANSFER_DST_BIT,\n"
        "      VK_SHARING_MODE_EXCLUSIVE, 0, NULL,\n"
        "   };\n"
        "   VkResult result = wsi->CreateBuffer(drv_chain->device, &buffer_info, &drv_chain->alloc, &image->blit.buffer);\n"
        "   if (result != VK_SUCCESS)\n"
        "      return result;\n\n"
        "   VkMemoryRequirements reqs;\n"
        "   wsi->GetBufferMemoryRequirements(drv_chain->device, image->blit.buffer, &reqs);\n"
        "   VkImportMemoryFdInfoKHR import_info = {\n"
        "      VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, NULL,\n"
        "      VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,\n"
        "      (int)(0x40000000u | bo),\n"
        "   };\n"
        "   VkMemoryAllocateInfo buf_mem_info = {\n"
        "      VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &import_info,\n"
        "      sz, info->select_blit_dst_memory_type(wsi, reqs.memoryTypeBits),\n"
        "   };\n"
        "   result = wsi->AllocateMemory(drv_chain->device, &buf_mem_info, &drv_chain->alloc, &image->blit.memory);\n"
        "   if (result != VK_SUCCESS)\n"
        "      return result;\n"
        "   result = wsi->BindBufferMemory(drv_chain->device, image->blit.buffer, image->blit.memory, off);\n"
        "   if (result != VK_SUCCESS)\n"
        "      return result;\n\n"
        "   wsi->GetImageMemoryRequirements(drv_chain->device, image->image, &reqs);\n"
        "   const VkMemoryDedicatedAllocateInfo mem_ded = {\n"
        "      VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, NULL, image->image, VK_NULL_HANDLE,\n"
        "   };\n"
        "   const VkMemoryAllocateInfo img_mem_info = {\n"
        "      VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &mem_ded,\n"
        "      reqs.size, info->select_image_memory_type(wsi, reqs.memoryTypeBits),\n"
        "   };\n"
        "   result = wsi->AllocateMemory(drv_chain->device, &img_mem_info, &drv_chain->alloc, &image->memory);\n"
        "   if (result != VK_SUCCESS)\n"
        "      return result;\n"
        "   image->num_planes = 1;\n"
        "   image->sizes[0] = info->linear_size;\n"
        "   image->row_pitches[0] = info->linear_stride;\n"
        "   image->offsets[0] = 0;\n"
        "   return VK_SUCCESS;\n"
        "}\n"
        "#endif\n\n"
        "static VkResult\n"
        "wsi_win32_image_init(VkDevice device_h,\n",
        "add D3D11 DXGI flip-model zero-copy swapchain & GEM-import buffer blit in wsi_common_win32.cpp",
    )
    replace_once(
        wsi_win32,
        "   if (chain->dxgi)\n"
        "      return VK_SUCCESS;\n",
        "   if (chain->dxgi)\n"
        "      return VK_SUCCESS;\n"
        "#ifdef FD_WDDM\n"
        "   if (chain->d3d11.active)\n"
        "      return VK_SUCCESS;\n"
        "#endif\n",
        "skip GDI CreateDIBSection when DXGI flip-model zero-copy is active",
    )
    replace_once(
        wsi_win32,
        "   if (image->dxgi.swapchain_res)\n"
        "      image->dxgi.swapchain_res->Release();\n",
        "   if (image->dxgi.swapchain_res)\n"
        "      image->dxgi.swapchain_res->Release();\n"
        "#ifdef FD_WDDM\n"
        "   if (image->d3d11.shared_tex) {\n"
        "      image->d3d11.shared_tex->Release();\n"
        "      image->d3d11.shared_tex = NULL;\n"
        "   }\n"
        "#endif\n",
        "release D3D11 shared texture in wsi_win32_image_finish",
    )
    replace_once(
        wsi_win32,
        "   DeleteDC(chain->chain_dc);\n",
        "   if (chain->chain_dc)\n"
        "      ReleaseDC(chain->wnd, chain->chain_dc);\n"
        "#ifdef FD_WDDM\n"
        "   if (chain->d3d11.ctx) chain->d3d11.ctx->Release();\n"
        "   if (chain->d3d11.sc) chain->d3d11.sc->Release();\n"
        "   if (chain->d3d11.dev) chain->d3d11.dev->Release();\n"
        "   if (chain->d3d11.d3d11_mod) FreeLibrary(chain->d3d11.d3d11_mod);\n"
        "#endif\n",
        "cleanup D3D11 DXGI swapchain and fix ReleaseDC leak",
    )
    replace_once(
        wsi_win32,
        "   if (chain->dxgi)\n"
        "      return wsi_win32_queue_present_dxgi(chain, image, damage);\n\n"
        "   char *ptr = (char *)image->base.cpu_map;\n",
        "   if (chain->dxgi)\n"
        "      return wsi_win32_queue_present_dxgi(chain, image, damage);\n\n"
        "#ifdef FD_WDDM\n"
        "   if (chain->d3d11.active && chain->d3d11.sc && image->d3d11.shared_tex) {\n"
        "      ID3D11Texture2D *bb = NULL;\n"
        "      if (SUCCEEDED(chain->d3d11.sc->GetBuffer(0, WSI_IID_ID3D11Texture2D, (void **)&bb)) && bb) {\n"
        "         chain->d3d11.ctx->CopyResource(bb, image->d3d11.shared_tex);\n"
        "         bb->Release();\n"
        "      }\n"
        "      UINT sync_int = (chain->base.present_mode == VK_PRESENT_MODE_FIFO_KHR) ? 1u : 0u;\n"
        "      UINT pflags = (chain->base.present_mode == VK_PRESENT_MODE_IMMEDIATE_KHR &&\n"
        "                     (chain->d3d11.sc_flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING))\n"
        "         ? DXGI_PRESENT_ALLOW_TEARING : 0u;\n"
        "      HRESULT hr = chain->d3d11.sc->Present(sync_int, pflags);\n"
        "      if (FAILED(hr) && pflags)\n"
        "         hr = chain->d3d11.sc->Present(sync_int, 0);\n"
        "      image->state = WSI_IMAGE_IDLE;\n"
        "      chain->status = SUCCEEDED(hr) ? VK_SUCCESS : VK_ERROR_OUT_OF_DATE_KHR;\n"
        "      return chain->status;\n"
        "   }\n"
        "   if (chain->base.fences[image_index])\n"
        "      chain->wsi->wsi->WaitForFences(chain->base.device, 1, &chain->base.fences[image_index], VK_TRUE, 2000000000ULL);\n"
        "#endif\n\n"
        "   char *ptr = (char *)image->base.cpu_map;\n",
        "zero-copy DXGI flip-model Present + synchronized GDI fallback in wsi_win32_queue_present",
    )
    replace_once(
        wsi_win32,
        "   if (image_params->image_type == WSI_IMAGE_TYPE_DXGI) {\n"
        "      result = wsi_win32_surface_create_swapchain_dxgi(surface, device, wsi, create_info, chain);\n"
        "      if (result != VK_SUCCESS)\n"
        "         goto fail;\n"
        "   }\n",
        "   if (image_params->image_type == WSI_IMAGE_TYPE_DXGI) {\n"
        "      result = wsi_win32_surface_create_swapchain_dxgi(surface, device, wsi, create_info, chain);\n"
        "      if (result != VK_SUCCESS)\n"
        "         goto fail;\n"
        "   }\n"
        "#ifdef FD_WDDM\n"
        "   else if (!wsi_device->sw && chain->base.blit.type == WSI_SWAPCHAIN_BUFFER_BLIT &&\n"
        "            wsi_win32_init_d3d11_dxgi(chain, surface->base.hwnd, create_info->imageExtent, num_images)) {\n"
        "      chain->base.image_info.linear_stride = chain->d3d11.shared_pitch;\n"
        "      chain->base.image_info.linear_size = chain->d3d11.shared_size;\n"
        "      chain->base.image_info.create_mem = wsi_create_wddm_buffer_image_mem;\n"
        "   }\n"
        "#endif\n",
        "wire D3D11 DXGI flip-model zero-copy path into wsi_win32_surface_create_swapchain",
    )

    # 15. Persistent Windows Mesa Disk Shader Cache (%LOCALAPPDATA%\Adreno740\shader_cache, atomic + CRC32)
    root_meson = root / "meson.build"
    replace_once(
        root_meson,
        "with_shader_cache = get_option('shader-cache') \\\n"
        "  .require(host_machine.system() != 'windows', error_message : 'Shader Cache does not currently work on Windows') \\\n"
        "  .allowed()\n",
        "with_shader_cache = get_option('shader-cache').allowed()\n",
        "allow Mesa shader-cache on Windows",
    )
    replace_once(
        root_meson,
        "elif with_shader_cache\n"
        "  error('Shader Cache requires compression')\n"
        "endif\n",
        "elif with_shader_cache and host_machine.system() != 'windows'\n"
        "  error('Shader Cache requires compression')\n"
        "endif\n",
        "allow uncompressed CRC32-verified shader cache on Windows",
    )

    compress_h = root / "src/util/compress.h"
    replace_once(
        compress_h,
        "#ifdef HAVE_COMPRESSION\n",
        "#if defined(HAVE_COMPRESSION) || defined(FD_WDDM)\n#include <stddef.h>\n",
        "expose compress.h prototypes for FD_WDDM shader cache",
    )

    compress_c = root / "src/util/compress.c"
    replace_once(
        compress_c,
        "#ifdef HAVE_COMPRESSION\n",
        "#if defined(HAVE_COMPRESSION) || defined(FD_WDDM)\n#include <string.h>\n",
        "compile compress.c pass-through helpers for FD_WDDM shader cache",
    )
    replace_once(
        compress_c,
        "#else\n"
        "   STATIC_ASSERT(false);\n"
        "#endif\n"
        "}\n\n"
        "/* Compress data and return the size of the compressed data */",
        "#else\n"
        "   return in_data_size;\n"
        "#endif\n"
        "}\n\n"
        "/* Compress data and return the size of the compressed data */",
        "pass-through util_compress_max_compressed_len on FD_WDDM",
    )
    replace_once(
        compress_c,
        "#else\n"
        "   STATIC_ASSERT(false);\n"
        "# endif\n"
        "}\n",
        "#else\n"
        "   if (out_buff_size < in_data_size) return 0;\n"
        "   memcpy(out_data, in_data, in_data_size);\n"
        "   return in_data_size;\n"
        "#endif\n"
        "}\n",
        "pass-through util_compress_deflate on FD_WDDM",
    )
    replace_once(
        compress_c,
        "#else\n"
        "   STATIC_ASSERT(false);\n"
        "#endif\n"
        "}\n\n"
        "#endif",
        "#else\n"
        "   if (in_data_size != out_data_size) return false;\n"
        "   memcpy(out_data, in_data, out_data_size);\n"
        "   return true;\n"
        "#endif\n"
        "}\n\n"
        "#endif",
        "pass-through util_compress_inflate on FD_WDDM",
    )

    dc_c = root / "src/util/disk_cache.c"
    replace_once(
        dc_c,
        "#include <ftw.h>\n",
        "#if !DETECT_OS_WINDOWS\n#include <ftw.h>\n#endif\n",
        "guard ftw.h on Windows in disk_cache.c",
    )
    replace_once(
        dc_c,
        "#include <sys/file.h>\n",
        "#if !DETECT_OS_WINDOWS\n#include <sys/file.h>\n#endif\n",
        "guard sys/file.h on Windows in disk_cache.c",
    )
    replace_once(
        dc_c,
        "#include <sys/mman.h>\n",
        "#if !DETECT_OS_WINDOWS\n#include <sys/mman.h>\n#endif\n",
        "guard sys/mman.h on Windows in disk_cache.c",
    )
    replace_once(
        dc_c,
        "   if (debug_get_bool_option(\"MESA_DISK_CACHE_SINGLE_FILE\", false))\n"
        "      cache_type = DISK_CACHE_SINGLE_FILE;\n"
        "   else if (debug_get_bool_option(\"MESA_DISK_CACHE_MULTI_FILE\", false))\n"
        "      cache_type = DISK_CACHE_MULTI_FILE;\n"
        "   else {\n"
        "      cache_type = DISK_CACHE_DATABASE;\n",
        "#if DETECT_OS_WINDOWS\n"
        "   cache_type = DISK_CACHE_MULTI_FILE;\n"
        "#else\n"
        "   if (debug_get_bool_option(\"MESA_DISK_CACHE_SINGLE_FILE\", false))\n"
        "      cache_type = DISK_CACHE_SINGLE_FILE;\n"
        "   else if (debug_get_bool_option(\"MESA_DISK_CACHE_MULTI_FILE\", false))\n"
        "      cache_type = DISK_CACHE_MULTI_FILE;\n"
        "   else {\n"
        "      cache_type = DISK_CACHE_DATABASE;\n",
        "select DISK_CACHE_MULTI_FILE on Windows",
    )
    replace_once(
        dc_c,
        "      if (!getenv(\"MESA_SHADER_CACHE_DIR\") && !getenv(\"MESA_GLSL_CACHE_DIR\"))\n"
        "         disk_cache_delete_old_cache();\n"
        "   }\n",
        "      if (!getenv(\"MESA_SHADER_CACHE_DIR\") && !getenv(\"MESA_GLSL_CACHE_DIR\"))\n"
        "         disk_cache_delete_old_cache();\n"
        "   }\n"
        "#endif\n",
        "close Windows cache_type branch in disk_cache.c",
    )

    dc_os_h = root / "src/util/disk_cache_os.h"
    replace_once(
        dc_os_h,
        "#if DETECT_OS_WINDOWS\n\n"
        "/* TODO: implement disk cache support on windows */\n\n"
        "#else\n",
        "#if 0\n\n"
        "#else\n",
        "expose disk_cache_os.h declarations on Windows",
    )
    replace_once(
        dc_os_h,
        "   /* A pointer to the mmapped index file within the cache directory. */\n"
        "   uint8_t *index_mmap;\n"
        "   size_t index_mmap_size;\n",
        "   /* A pointer to the mmapped index file within the cache directory. */\n"
        "   uint8_t *index_mmap;\n"
        "   size_t index_mmap_size;\n"
        "#if DETECT_OS_WINDOWS\n"
        "   void *index_file_handle;\n"
        "   void *index_map_handle;\n"
        "#endif\n",
        "add Win32 file-mapping handles to struct disk_cache",
    )

    dc_os_c = root / "src/util/disk_cache_os.c"
    replace_once(
        dc_os_c,
        "#if DETECT_OS_WINDOWS\n"
        "/* TODO: implement disk cache support on windows */\n",
        "#if DETECT_OS_WINDOWS\n"
        "#include <stdio.h>\n"
        "#include \"util/ralloc.h\"\n"
        "#include \"util/u_atomic.h\"\n"
        "#include \"util/mesa-sha1.h\"\n"
        "#include \"util/rand_xor.h\"\n\n"
        "#define A740_DC_MAGIC 0x30343741u /* 'A740' */\n"
        "struct win_dc_hdr {\n"
        "   uint32_t magic;\n"
        "   uint32_t crc32;\n"
        "   uint32_t data_size;\n"
        "   uint32_t driver_blob_size;\n"
        "};\n\n"
        "static bool\n"
        "win_mkdir_parents(const char *path)\n"
        "{\n"
        "   if (!path || !path[0]) return false;\n"
        "   char *tmp = strdup(path);\n"
        "   if (!tmp) return false;\n"
        "   for (char *p = tmp; *p; p++) {\n"
        "      if (*p == '/') *p = '\\\\';\n"
        "   }\n"
        "   for (char *p = tmp + 1; *p; p++) {\n"
        "      if (*p == '\\\\') {\n"
        "         if (p > tmp && *(p - 1) == ':') continue;\n"
        "         *p = '\\0';\n"
        "         CreateDirectoryA(tmp, NULL);\n"
        "         *p = '\\\\';\n"
        "      }\n"
        "   }\n"
        "   CreateDirectoryA(tmp, NULL);\n"
        "   DWORD attrs = GetFileAttributesA(tmp);\n"
        "   free(tmp);\n"
        "   return (attrs != INVALID_FILE_ATTRIBUTES) && ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0);\n"
        "}\n\n"
        "bool\n"
        "disk_cache_enabled(void)\n"
        "{\n"
        "   if (debug_get_bool_option(\"MESA_SHADER_CACHE_DISABLE\", false) ||\n"
        "       debug_get_bool_option(\"MESA_GLSL_CACHE_DISABLE\", false))\n"
        "      return false;\n"
        "   return true;\n"
        "}\n\n"
        "char *\n"
        "disk_cache_generate_cache_dir(void *mem_ctx, const char *gpu_name,\n"
        "                              const char *driver_id,\n"
        "                              enum disk_cache_type cache_type)\n"
        "{\n"
        "   (void)gpu_name; (void)driver_id; (void)cache_type;\n"
        "   char base[MAX_PATH];\n"
        "   const char *env = getenv(\"MESA_SHADER_CACHE_DIR\");\n"
        "   if (!env || !env[0]) env = getenv(\"MESA_GLSL_CACHE_DIR\");\n"
        "   if (env && env[0]) {\n"
        "      snprintf(base, sizeof(base), \"%s\", env);\n"
        "   } else {\n"
        "      DWORD n = GetEnvironmentVariableA(\"LOCALAPPDATA\", base, sizeof(base) - 32);\n"
        "      if (n == 0 || n >= sizeof(base) - 32)\n"
        "         n = GetTempPathA(sizeof(base) - 32, base);\n"
        "      if (n == 0)\n"
        "         return NULL;\n"
        "      while (n > 0 && (base[n - 1] == '\\\\' || base[n - 1] == '/')) base[--n] = '\\0';\n"
        "      snprintf(base + n, sizeof(base) - n, \"\\\\Adreno740\\\\shader_cache\");\n"
        "   }\n"
        "   if (!win_mkdir_parents(base))\n"
        "      return NULL;\n"
        "   return ralloc_strdup(mem_ctx, base);\n"
        "}\n\n"
        "void\n"
        "disk_cache_touch_cache_user_marker(char *path) { (void)path; }\n\n"
        "void\n"
        "disk_cache_delete_old_cache(void) {}\n\n"
        "bool\n"
        "disk_cache_mmap_cache_index(void *mem_ctx, struct disk_cache *cache, char *path)\n"
        "{\n"
        "   (void)mem_ctx;\n"
        "   size_t size = sizeof(*cache->size) + CACHE_INDEX_MAX_KEYS * CACHE_KEY_SIZE;\n"
        "   char idx_path[MAX_PATH];\n"
        "   snprintf(idx_path, sizeof(idx_path), \"%s\\\\index\", path);\n"
        "   HANDLE hf = CreateFileA(idx_path, GENERIC_READ | GENERIC_WRITE,\n"
        "                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,\n"
        "                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);\n"
        "   if (hf != INVALID_HANDLE_VALUE) {\n"
        "      LARGE_INTEGER li;\n"
        "      li.QuadPart = (LONGLONG)size;\n"
        "      if (SetFilePointerEx(hf, li, NULL, FILE_BEGIN) && SetEndOfFile(hf)) {\n"
        "         HANDLE hm = CreateFileMappingA(hf, NULL, PAGE_READWRITE, 0, (DWORD)size, NULL);\n"
        "         if (hm) {\n"
        "            void *view = MapViewOfFile(hm, FILE_MAP_ALL_ACCESS, 0, 0, size);\n"
        "            if (view) {\n"
        "               cache->index_file_handle = hf;\n"
        "               cache->index_map_handle = hm;\n"
        "               cache->index_mmap = (uint8_t *)view;\n"
        "               cache->index_mmap_size = size;\n"
        "               cache->size = (p_atomic_uint64_t *)cache->index_mmap;\n"
        "               cache->stored_keys = cache->index_mmap + sizeof(*cache->size);\n"
        "               return true;\n"
        "            }\n"
        "            CloseHandle(hm);\n"
        "         }\n"
        "      }\n"
        "      CloseHandle(hf);\n"
        "   }\n"
        "   cache->index_mmap = (uint8_t *)calloc(1, size);\n"
        "   if (!cache->index_mmap) return false;\n"
        "   cache->index_mmap_size = size;\n"
        "   cache->size = (p_atomic_uint64_t *)cache->index_mmap;\n"
        "   cache->stored_keys = cache->index_mmap + sizeof(*cache->size);\n"
        "   return true;\n"
        "}\n\n"
        "void\n"
        "disk_cache_destroy_mmap(struct disk_cache *cache)\n"
        "{\n"
        "   if (cache->index_map_handle) {\n"
        "      if (cache->index_mmap) UnmapViewOfFile(cache->index_mmap);\n"
        "      CloseHandle((HANDLE)cache->index_map_handle);\n"
        "      if (cache->index_file_handle) CloseHandle((HANDLE)cache->index_file_handle);\n"
        "      cache->index_map_handle = NULL;\n"
        "      cache->index_file_handle = NULL;\n"
        "      cache->index_mmap = NULL;\n"
        "   } else if (cache->index_mmap) {\n"
        "      free(cache->index_mmap);\n"
        "      cache->index_mmap = NULL;\n"
        "   }\n"
        "}\n\n"
        "char *\n"
        "disk_cache_get_cache_filename(struct disk_cache *cache, const cache_key key)\n"
        "{\n"
        "   char buf[41];\n"
        "   _mesa_sha1_format(buf, key);\n"
        "   char dir[MAX_PATH];\n"
        "   snprintf(dir, sizeof(dir), \"%s\\\\%c%c\", cache->path, buf[0], buf[1]);\n"
        "   CreateDirectoryA(dir, NULL);\n"
        "   size_t len = strlen(dir) + 1 + strlen(buf + 2) + 1;\n"
        "   char *filename = (char *)malloc(len);\n"
        "   if (!filename)\n"
        "      return NULL;\n"
        "   snprintf(filename, len, \"%s\\\\%s\", dir, buf + 2);\n"
        "   return filename;\n"
        "}\n\n"
        "void\n"
        "disk_cache_evict_item(struct disk_cache *cache, char *filename)\n"
        "{\n"
        "   if (!filename) return;\n"
        "   WIN32_FILE_ATTRIBUTE_DATA fad;\n"
        "   uint64_t sz = 0;\n"
        "   if (GetFileAttributesExA(filename, GetFileExInfoStandard, &fad))\n"
        "      sz = ((uint64_t)fad.nFileSizeHigh << 32) | (uint64_t)fad.nFileSizeLow;\n"
        "   if (DeleteFileA(filename) && cache && cache->size && sz > 0) {\n"
        "      uint64_t cur = p_atomic_read_relaxed(&cache->size->value);\n"
        "      p_atomic_add(&cache->size->value, cur >= sz ? -(int64_t)sz : -(int64_t)cur);\n"
        "   }\n"
        "   free(filename);\n"
        "}\n\n"
        "void\n"
        "disk_cache_evict_lru_item(struct disk_cache *cache)\n"
        "{\n"
        "   if (!cache || !cache->path) return;\n"
        "   static const char hex[] = \"0123456789abcdef\";\n"
        "   unsigned b = (unsigned)(rand_xorshift128plus(cache->seed_xorshift128plus) & 0xffu);\n"
        "   char pat[MAX_PATH];\n"
        "   snprintf(pat, sizeof(pat), \"%s\\\\%c%c\\\\*\", cache->path, hex[b >> 4], hex[b & 0xf]);\n"
        "   WIN32_FIND_DATAA fd;\n"
        "   HANDLE h = FindFirstFileA(pat, &fd);\n"
        "   if (h == INVALID_HANDLE_VALUE) return;\n"
        "   char oldest[MAX_PATH] = {0};\n"
        "   uint64_t oldest_time = ~0ULL;\n"
        "   do {\n"
        "      if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;\n"
        "      uint64_t t = ((uint64_t)fd.ftLastAccessTime.dwHighDateTime << 32) | fd.ftLastAccessTime.dwLowDateTime;\n"
        "      if (t < oldest_time) {\n"
        "         oldest_time = t;\n"
        "         snprintf(oldest, sizeof(oldest), \"%s\\\\%c%c\\\\%s\", cache->path, hex[b >> 4], hex[b & 0xf], fd.cFileName);\n"
        "      }\n"
        "   } while (FindNextFileA(h, &fd));\n"
        "   FindClose(h);\n"
        "   if (oldest[0]) {\n"
        "      char *dup = strdup(oldest);\n"
        "      if (dup) disk_cache_evict_item(cache, dup);\n"
        "   }\n"
        "}\n\n"
        "void\n"
        "disk_cache_write_item_to_disk(struct disk_cache_put_job *dc_job, char *filename)\n"
        "{\n"
        "   struct disk_cache *cache = dc_job->cache;\n"
        "   if (!cache || !filename || !dc_job->data || dc_job->size == 0) return;\n"
        "   char tmp[MAX_PATH];\n"
        "   snprintf(tmp, sizeof(tmp), \"%s.%lu.%lu.tmp\", filename,\n"
        "            (unsigned long)GetCurrentProcessId(), (unsigned long)GetCurrentThreadId());\n"
        "   HANDLE hf = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);\n"
        "   if (hf == INVALID_HANDLE_VALUE) return;\n"
        "   struct win_dc_hdr hdr;\n"
        "   hdr.magic = A740_DC_MAGIC;\n"
        "   hdr.data_size = (uint32_t)dc_job->size;\n"
        "   hdr.driver_blob_size = (uint32_t)cache->driver_keys_blob_size;\n"
        "   uint32_t crc = util_hash_crc32(cache->driver_keys_blob, cache->driver_keys_blob_size);\n"
        "   crc ^= util_hash_crc32(dc_job->data, dc_job->size);\n"
        "   hdr.crc32 = crc;\n"
        "   DWORD wr = 0;\n"
        "   bool ok = WriteFile(hf, &hdr, sizeof(hdr), &wr, NULL) && wr == sizeof(hdr);\n"
        "   if (ok && cache->driver_keys_blob_size > 0)\n"
        "      ok = WriteFile(hf, cache->driver_keys_blob, (DWORD)cache->driver_keys_blob_size, &wr, NULL) &&\n"
        "           wr == (DWORD)cache->driver_keys_blob_size;\n"
        "   if (ok)\n"
        "      ok = WriteFile(hf, dc_job->data, (DWORD)dc_job->size, &wr, NULL) && wr == (DWORD)dc_job->size;\n"
        "   CloseHandle(hf);\n"
        "   if (ok && MoveFileExA(tmp, filename, MOVEFILE_REPLACE_EXISTING)) {\n"
        "      if (cache->size)\n"
        "         p_atomic_add(&cache->size->value, (int64_t)(sizeof(hdr) + cache->driver_keys_blob_size + dc_job->size));\n"
        "   } else {\n"
        "      DeleteFileA(tmp);\n"
        "   }\n"
        "}\n\n"
        "void *\n"
        "disk_cache_load_item(struct disk_cache *cache, char *filename, size_t *size)\n"
        "{\n"
        "   if (!cache || !filename) { free(filename); return NULL; }\n"
        "   HANDLE hf = CreateFileA(filename, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,\n"
        "                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);\n"
        "   free(filename);\n"
        "   if (hf == INVALID_HANDLE_VALUE) return NULL;\n"
        "   struct win_dc_hdr hdr;\n"
        "   DWORD rd = 0;\n"
        "   if (!ReadFile(hf, &hdr, sizeof(hdr), &rd, NULL) || rd != sizeof(hdr) ||\n"
        "       hdr.magic != A740_DC_MAGIC || hdr.driver_blob_size != cache->driver_keys_blob_size ||\n"
        "       hdr.data_size == 0 || hdr.data_size > (64u * 1024u * 1024u)) {\n"
        "      CloseHandle(hf);\n"
        "      return NULL;\n"
        "   }\n"
        "   if (hdr.driver_blob_size > 0) {\n"
        "      uint8_t *drv = (uint8_t *)malloc(hdr.driver_blob_size);\n"
        "      if (!drv || !ReadFile(hf, drv, hdr.driver_blob_size, &rd, NULL) ||\n"
        "          rd != hdr.driver_blob_size || memcmp(drv, cache->driver_keys_blob, hdr.driver_blob_size) != 0) {\n"
        "         free(drv);\n"
        "         CloseHandle(hf);\n"
        "         return NULL;\n"
        "      }\n"
        "      free(drv);\n"
        "   }\n"
        "   uint8_t *data = (uint8_t *)malloc(hdr.data_size);\n"
        "   if (!data || !ReadFile(hf, data, hdr.data_size, &rd, NULL) || rd != hdr.data_size) {\n"
        "      free(data);\n"
        "      CloseHandle(hf);\n"
        "      return NULL;\n"
        "   }\n"
        "   CloseHandle(hf);\n"
        "   uint32_t crc = util_hash_crc32(cache->driver_keys_blob, cache->driver_keys_blob_size);\n"
        "   crc ^= util_hash_crc32(data, hdr.data_size);\n"
        "   if (crc != hdr.crc32) {\n"
        "      free(data);\n"
        "      return NULL;\n"
        "   }\n"
        "   if (size) *size = hdr.data_size;\n"
        "   return data;\n"
        "}\n\n"
        "bool disk_cache_load_cache_index_foz(void *m, struct disk_cache *c) { (void)m; (void)c; return false; }\n"
        "bool disk_cache_write_item_to_disk_foz(struct disk_cache_put_job *j) { (void)j; return false; }\n"
        "void *disk_cache_load_item_foz(struct disk_cache *c, const cache_key k, size_t *s) { (void)c; (void)k; (void)s; return NULL; }\n"
        "bool disk_cache_db_load_cache_index(void *m, struct disk_cache *c) { (void)m; (void)c; return false; }\n"
        "bool disk_cache_db_write_item_to_disk(struct disk_cache_put_job *j) { (void)j; return false; }\n"
        "void *disk_cache_db_load_item(struct disk_cache *c, const cache_key k, size_t *s) { (void)c; (void)k; (void)s; return NULL; }\n",
        "implement atomic CRC32-verified Windows Disk Shader Cache in disk_cache_os.c",
    )
    replace_once(
        dc_os_c,
        "   HANDLE mod_as_file = CreateFileW(\n"
        "        filename,\n"
        "        GENERIC_READ,\n"
        "        FILE_SHARE_READ,\n",
        "   HANDLE mod_as_file = CreateFileW(\n"
        "        filename,\n"
        "        GENERIC_READ,\n"
        "        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,\n",
        "allow shared read/write/delete when querying DLL file time for disk cache key",
    )

    ir3_dc_c = root / "src/freedreno/ir3/ir3_disk_cache.c"
    if ir3_dc_c.is_file():
        replace_once(
            ir3_dc_c,
            "#ifdef FD_WDDM\n"
            "   return;   /* no ELF build-id on Windows: no on-disk shader cache */\n"
            "#else\n",
            "#ifdef FD_WDDM\n"
            "   const char *renderer = fd_dev_name(compiler->dev_id);\n"
            "   struct mesa_sha1 ctx;\n"
            "   _mesa_sha1_init(&ctx);\n"
            "   if (!disk_cache_get_function_identifier((void *)ir3_disk_cache_init, &ctx))\n"
            "      return;\n"
            "   uint8_t id_sha1[20];\n"
            "   _mesa_sha1_final(&ctx, id_sha1);\n"
            "   char timestamp[41];\n"
            "   _mesa_sha1_format(timestamp, id_sha1);\n"
            "   uint64_t driver_flags = ir3_shader_debug;\n"
            "   if (compiler->options.robust_buffer_access2)\n"
            "      driver_flags |= IR3_DBG_ROBUST_UBO_ACCESS;\n"
            "   compiler->disk_cache = disk_cache_create(renderer, timestamp, driver_flags);\n"
            "#else\n",
            "enable ir3 on-disk shader cache on Windows (D3D11 + OpenGL) via DLL timestamp",
        )

    # 16. ARM64X / ARM64EC architecture detection fixes (Clang defines _M_X64/__x86_64__ on arm64ec)
    det_arch = root / "src/util/detect_arch.h"
    replace_once(
        det_arch,
        "#if defined(__x86_64__) /* gcc */ || defined(_M_X64) /* msvc */ || defined(_M_AMD64) /* msvc */ || defined(__x86_64) /* Sun cc */\n"
        "#define DETECT_ARCH_X86_64 1\n"
        "#endif",
        "#if (defined(__x86_64__) /* gcc */ || defined(_M_X64) /* msvc */ || defined(_M_AMD64) /* msvc */ || defined(__x86_64) /* Sun cc */) && !defined(_M_ARM64EC) && !defined(__arm64ec__)\n"
        "#define DETECT_ARCH_X86_64 1\n"
        "#endif",
        "exclude ARM64EC from DETECT_ARCH_X86_64",
    )
    replace_once(
        det_arch,
        "#if defined(__aarch64__) || defined(_M_ARM64) || defined(_M_ARM64EC)\n"
        "#define DETECT_ARCH_AARCH64 1\n"
        "#endif",
        "#if defined(__aarch64__) || defined(_M_ARM64) || defined(_M_ARM64EC) || defined(__arm64ec__)\n"
        "#define DETECT_ARCH_AARCH64 1\n"
        "#endif",
        "include __arm64ec__ in DETECT_ARCH_AARCH64",
    )

    b3_impl = root / "src/util/blake3/blake3_impl.h"
    replace_once(
        b3_impl,
        "#if defined(__x86_64__) || defined(_M_X64) && !defined(_M_ARM64EC)\n"
        "#define IS_X86\n"
        "#define IS_X86_64\n"
        "#endif",
        "#if (defined(__x86_64__) || defined(_M_X64)) && !defined(_M_ARM64EC) && !defined(__arm64ec__)\n"
        "#define IS_X86\n"
        "#define IS_X86_64\n"
        "#endif",
        "fix operator precedence & __arm64ec__ in blake3_impl.h",
    )
    replace_once(
        b3_impl,
        "#if defined(__aarch64__) || defined(_M_ARM64)|| defined(_M_ARM64EC)\n"
        "#define IS_AARCH64\n"
        "#endif",
        "#if defined(__aarch64__) || defined(_M_ARM64) || defined(_M_ARM64EC) || defined(__arm64ec__)\n"
        "#define IS_AARCH64\n"
        "#endif",
        "include __arm64ec__ in blake3 IS_AARCH64",
    )

    rnd_h = root / "src/util/rounding.h"
    if rnd_h.is_file():
        rt = rnd_h.read_text()
        rt2 = rt.replace(
            "(defined(_M_X64) && !defined(_M_ARM64EC))",
            "(defined(_M_X64) && !defined(_M_ARM64EC) && !defined(__arm64ec__))",
        )
        if rt2 != rt:
            rnd_h.write_text(rt2)
            print("  [patched] rounding.h: exclude __arm64ec__ from SSE intrinsics")

    # 17. Fix LLVM 23 libc++ strict C++17 error in freedreno_common.h:
    #     missing #include <type_traits> & invalid "typename std::underlying_type_t<E>"
    fd_common = root / "src/freedreno/common/freedreno_common.h"
    replace_once(
        fd_common,
        "#include <tuple>\n",
        "#include <tuple>\n#include <type_traits>\n",
        "include <type_traits> in freedreno_common.h for LLVM 23 libc++",
    )
    replace_once(
        fd_common,
        "   using underlying = typename std::underlying_type_t<E>;\n",
        "   using underlying = typename std::underlying_type<E>::type;\n",
        "fix invalid typename std::underlying_type_t<E> in freedreno_common.h",
    )

    # 18. CRITICAL Windows 11 ARM64 EL0 fix in Turnip (src/freedreno/vulkan/tu_knl.cc):
    #     Windows ARM64 clears SCTLR_EL1.UCT and SCTLR_EL1.UCI for EL0 user-mode processes,
    #     so `mrs ctr_el0` (in tu_get_l1_dcache_size) and `dc cvac`/`dc civac` (in tu_bo_sync_cache)
    #     trap with STATUS_ILLEGAL_INSTRUCTION (0xC000001D), crashing dxgiadaptercache.exe,
    #     devicecensus.exe, StartMenuExperienceHost, and every vkd3d-proton D3D12 app!
    #     SM8550 Adreno 740 SMMU is fully inner-shareable hardware-coherent; return 64B cacheline
    #     and use a memory barrier on Windows instead of privileged EL0 cache instructions.
    tu_knl = root / "src/freedreno/vulkan/tu_knl.cc"
    replace_once(
        tu_knl,
        "void\n"
        "tu_bo_sync_cache(struct tu_device *dev,\n"
        "                 struct tu_bo *bo,\n"
        "                 VkDeviceSize offset,\n"
        "                 VkDeviceSize size,\n"
        "                 enum tu_mem_sync_op op)\n"
        "{\n"
        "   uintptr_t level1_dcache_size = dev->physical_device->level1_dcache_size;\n",
        "void\n"
        "tu_bo_sync_cache(struct tu_device *dev,\n"
        "                 struct tu_bo *bo,\n"
        "                 VkDeviceSize offset,\n"
        "                 VkDeviceSize size,\n"
        "                 enum tu_mem_sync_op op)\n"
        "{\n"
        "#if DETECT_OS_WINDOWS\n"
        "   (void)dev; (void)bo; (void)offset; (void)size; (void)op;\n"
        "   __sync_synchronize();\n"
        "   return;\n"
        "#endif\n"
        "   uintptr_t level1_dcache_size = dev->physical_device->level1_dcache_size;\n",
        "avoid illegal EL0 dc cvac/civac in tu_bo_sync_cache on Windows ARM64",
    )
    replace_once(
        tu_knl,
        "#if DETECT_ARCH_AARCH64 &&                                                   \\\n"
        "   (!defined(_SC_LEVEL1_DCACHE_LINESIZE) || DETECT_OS_ANDROID)\n"
        "   /* Bionic does not implement _SC_LEVEL1_DCACHE_LINESIZE properly: */\n"
        "   uint64_t ctr_el0;\n"
        "   asm(\"mrs\\t%x0, ctr_el0\" : \"=r\"(ctr_el0));\n"
        "   return 4 << ((ctr_el0 >> 16) & 0xf);\n",
        "#if DETECT_OS_WINDOWS\n"
        "   /* Windows ARM64 traps mrs CTR_EL0 (0xC000001D) at EL0; SM8550 Kryo L1D line = 64B */\n"
        "   return 64;\n"
        "#elif DETECT_ARCH_AARCH64 &&                                                 \\\n"
        "   (!defined(_SC_LEVEL1_DCACHE_LINESIZE) || DETECT_OS_ANDROID)\n"
        "   /* Bionic does not implement _SC_LEVEL1_DCACHE_LINESIZE properly: */\n"
        "   uint64_t ctr_el0;\n"
        "   asm(\"mrs\\t%x0, ctr_el0\" : \"=r\"(ctr_el0));\n"
        "   return 4 << ((ctr_el0 >> 16) & 0xf);\n",
        "avoid illegal EL0 mrs ctr_el0 in tu_get_l1_dcache_size on Windows ARM64",
    )

    # 19. Fix upstream Mesa d3d10umd Resource.cpp NULL-deref typo & freedreno_bo NULL guards:
    #     Resource.cpp checked `if (!pResource)` instead of `if (!pResource->resource)`, causing
    #     Explorer.EXE and StartMenuExperienceHost 0xC0000005 crashes on unsupported resource creates.
    d3d10_res = root / "src/gallium/frontends/d3d10umd/Resource.cpp"
    if d3d10_res.is_file():
        replace_once(
            d3d10_res,
            "   pResource->resource = screen->resource_create(screen, &templat);\n"
            "   if (!pResource) {\n",
            "   pResource->resource = screen->resource_create(screen, &templat);\n"
            "   if (!pResource->resource) {\n",
            "fix upstream Resource.cpp NULL check (!pResource -> !pResource->resource)",
        )
    fd_bo_c = root / "src/freedreno/drm/freedreno_bo.c"
    if fd_bo_c.is_file():
        replace_once(
            fd_bo_c,
            "struct fd_bo *\nfd_bo_ref(struct fd_bo *bo)\n{\n   ref(&bo->refcnt);\n",
            "struct fd_bo *\nfd_bo_ref(struct fd_bo *bo)\n{\n   if (!bo)\n      return NULL;\n   ref(&bo->refcnt);\n",
            "NULL guard in fd_bo_ref",
        )
        replace_once(
            fd_bo_c,
            "void *\n__fd_bo_map(struct fd_bo *bo)\n{\n   if (!bo->map) {\n",
            "void *\n__fd_bo_map(struct fd_bo *bo)\n{\n   if (!bo)\n      return NULL;\n   if (!bo->map) {\n",
            "NULL guard in __fd_bo_map",
        )
        replace_once(
            fd_bo_c,
            "void\nfd_bo_mark_for_dump(struct fd_bo *bo)\n{\n   bo->reloc_flags |= FD_RELOC_DUMP;\n}",
            "void\nfd_bo_mark_for_dump(struct fd_bo *bo)\n{\n   if (!bo)\n      return;\n   bo->reloc_flags |= FD_RELOC_DUMP;\n}",
            "NULL guard in fd_bo_mark_for_dump (OOM safety)",
        )
        replace_once(
            fd_bo_c,
            "void *\nfd_bo_map(struct fd_bo *bo)\n{\n   /* don't allow mmap'ing something allocated with FD_BO_NOMAP\n",
            "void *\nfd_bo_map(struct fd_bo *bo)\n{\n   if (!bo)\n      return NULL;\n   /* don't allow mmap'ing something allocated with FD_BO_NOMAP\n",
            "NULL guard in fd_bo_map",
        )

    # 20. OOM safety in freedreno_bo_heap.c & purged-stub leak fix in freedreno_bo_cache.c
    fd_heap_c = root / "src/freedreno/drm/freedreno_bo_heap.c"
    if fd_heap_c.is_file():
        replace_once(
            fd_heap_c,
            "static uint64_t\n"
            "sa_iova(struct fd_bo *bo)\n"
            "{\n"
            "   struct sa_bo *s = to_sa_bo(bo);\n\n"
            "   return s->heap->blocks[block_idx(s)]->iova + block_offset(s);\n"
            "}",
            "static uint64_t\n"
            "sa_iova(struct fd_bo *bo)\n"
            "{\n"
            "   struct sa_bo *s = to_sa_bo(bo);\n"
            "   struct fd_bo *blk = s->heap->blocks[block_idx(s)];\n\n"
            "   return blk ? blk->iova + block_offset(s) : 0;\n"
            "}",
            "NULL block guard in sa_iova (OOM safety)",
        )
        replace_once(
            fd_heap_c,
            "   if (!heap->blocks[idx]) {\n"
            "      heap->blocks[idx] = fd_bo_new(\n"
            "            heap->dev, FD_BO_HEAP_BLOCK_SIZE, heap->flags | _FD_BO_HINT_HEAP,\n"
            "            \"heap-%x-block-%u\", heap->flags, idx);\n"
            "      if (heap->flags == RING_FLAGS)\n"
            "         fd_bo_mark_for_dump(heap->blocks[idx]);\n"
            "   }\n"
            "   /* Take a reference to the backing obj: */\n"
            "   fd_bo_ref(heap->blocks[idx]);",
            "   if (!heap->blocks[idx]) {\n"
            "      heap->blocks[idx] = fd_bo_new(\n"
            "            heap->dev, FD_BO_HEAP_BLOCK_SIZE, heap->flags | _FD_BO_HINT_HEAP,\n"
            "            \"heap-%x-block-%u\", heap->flags, idx);\n"
            "      if (!heap->blocks[idx]) {\n"
            "         util_vma_heap_free(&heap->heap, s->offset, size);\n"
            "         free(s);\n"
            "         simple_mtx_unlock(&heap->lock);\n"
            "         return NULL;\n"
            "      }\n"
            "      if (heap->flags == RING_FLAGS)\n"
            "         fd_bo_mark_for_dump(heap->blocks[idx]);\n"
            "   }\n"
            "   /* Take a reference to the backing obj: */\n"
            "   fd_bo_ref(heap->blocks[idx]);",
            "handle fd_bo_new OOM cleanly in fd_bo_heap_alloc",
        )

    fd_cache_c = root / "src/freedreno/drm/freedreno_bo_cache.c"
    if fd_cache_c.is_file():
        replace_once(
            fd_cache_c,
            "         bucket->hits++;\n"
            "         fd_dbg_cache_hits++;\n"
            "         fd_alloc_log(bo, FD_ALLOC_CACHE, FD_ALLOC_ACTIVE);\n"
            "         return bo;\n",
            "         bucket->hits++;\n"
            "         fd_dbg_cache_hits++;\n"
            "         fd_alloc_log(bo, FD_ALLOC_CACHE, FD_ALLOC_ACTIVE);\n"
            "         if (!list_is_empty(&freelist))\n"
            "            fd_bo_del_list_nocache(&freelist);\n"
            "         return bo;\n",
            "drain purged freelist before returning cache hit in fd_bo_cache_alloc",
        )

    # 21. Eliminate 16-24 MB stripTex reallocation churn in d3d10umd Rasterizer.cpp:
    #     compute 1-px unaligned edge strips first (skip alloc entirely when scissor is even-aligned),
    #     and reuse stripTex for any smaller RT of the same format (grow monotonically with MAX2).
    d3d10_rast = root / "src/gallium/frontends/d3d10umd/Rasterizer.cpp"
    if d3d10_rast.is_file():
        replace_once(
            d3d10_rast,
            "   if (!S->stripTex || S->stripTex->width0 != rt->width0 || S->stripTex->height0 != rt->height0 ||\n"
            "       S->stripTex->format != rt->format) {\n"
            "      pipe_resource_reference(&S->stripTex, NULL);\n"
            "      struct pipe_resource tmpl;\n"
            "      memset(&tmpl, 0, sizeof(tmpl));\n"
            "      tmpl.target = PIPE_TEXTURE_2D;\n"
            "      tmpl.format = rt->format;\n"
            "      tmpl.width0 = rt->width0;\n"
            "      tmpl.height0 = rt->height0;\n"
            "      tmpl.depth0 = 1;\n"
            "      tmpl.array_size = 1;\n"
            "      tmpl.bind = PIPE_BIND_RENDER_TARGET | PIPE_BIND_SAMPLER_VIEW;\n"
            "      tmpl.usage = PIPE_USAGE_DEFAULT;\n"
            "      S->stripTex = d->screen->resource_create(d->screen, &tmpl);\n"
            "      if (!S->stripTex)\n"
            "         return;\n"
            "   }\n"
            "   unsigned n = 0;\n"
            "   struct pipe_box *b = S->strips;\n"
            "   if (ax0 < x0) { topaz_box(&b[n++], ax0, ay0, x0 - ax0, ay1 - ay0); }\n"
            "   if (ax1 > x1) { topaz_box(&b[n++], x1, ay0, ax1 - x1, ay1 - ay0); }\n"
            "   if (ay0 < y0) { topaz_box(&b[n++], x0, ay0, MIN2(x1, w) - x0, y0 - ay0); }\n"
            "   if (ay1 > y1) { topaz_box(&b[n++], x0, y1, MIN2(x1, w) - x0, ay1 - y1); }\n"
            "   for (unsigned i = 0; i < n; i++)\n",
            "   unsigned n = 0;\n"
            "   struct pipe_box *b = S->strips;\n"
            "   if (ax0 < x0) { topaz_box(&b[n++], ax0, ay0, x0 - ax0, ay1 - ay0); }\n"
            "   if (ax1 > x1) { topaz_box(&b[n++], x1, ay0, ax1 - x1, ay1 - ay0); }\n"
            "   if (ay0 < y0) { topaz_box(&b[n++], x0, ay0, MIN2(x1, w) - x0, y0 - ay0); }\n"
            "   if (ay1 > y1) { topaz_box(&b[n++], x0, y1, MIN2(x1, w) - x0, ay1 - y1); }\n"
            "   if (n == 0)\n"
            "      return;\n"
            "   if (!S->stripTex || S->stripTex->width0 < rt->width0 || S->stripTex->height0 < rt->height0 ||\n"
            "       S->stripTex->format != rt->format) {\n"
            "      unsigned wantW = S->stripTex && S->stripTex->format == rt->format ? MAX2(S->stripTex->width0, rt->width0) : rt->width0;\n"
            "      unsigned wantH = S->stripTex && S->stripTex->format == rt->format ? MAX2(S->stripTex->height0, rt->height0) : rt->height0;\n"
            "      pipe_resource_reference(&S->stripTex, NULL);\n"
            "      struct pipe_resource tmpl;\n"
            "      memset(&tmpl, 0, sizeof(tmpl));\n"
            "      tmpl.target = PIPE_TEXTURE_2D;\n"
            "      tmpl.format = rt->format;\n"
            "      tmpl.width0 = wantW;\n"
            "      tmpl.height0 = wantH;\n"
            "      tmpl.depth0 = 1;\n"
            "      tmpl.array_size = 1;\n"
            "      tmpl.bind = PIPE_BIND_RENDER_TARGET | PIPE_BIND_SAMPLER_VIEW;\n"
            "      tmpl.usage = PIPE_USAGE_DEFAULT;\n"
            "      S->stripTex = d->screen->resource_create(d->screen, &tmpl);\n"
            "      if (!S->stripTex)\n"
            "         return;\n"
            "   }\n"
            "   for (unsigned i = 0; i < n; i++)\n",
            "reuse stripTex monotonically & skip alloc on even-aligned scissors in topaz_strips_save",
        )

    # 22. Fix critical Windows CRITICAL_SECTION use-after-delete crash in util_queue_finish / util_barrier_wait:
    #     Upstream Mesa src/util/u_thread.c Windows fallback util_barrier_wait() unconditionally returned
    #     `true` on EVERY thread, and src/util/u_queue.c util_queue_finish_execute() immediately called
    #     util_barrier_destroy(barrier) -> DeleteCriticalSection(&barrier->mutex) on worker threads while
    #     sibling threads were still waking in SleepConditionVariableCS -> ntdll!RtlpWaitOnCriticalSection
    #     dereferenced cs->DebugInfo == NULL (0xC0000005 at ntdll.dll+0x37570, crashing Explorer.EXE in
    #     D12DestroyDevice -> disk_cache_destroy -> util_queue_finish whenever disk$ grew to >= 2 threads!).
    u_thread_c = root / "src/util/u_thread.c"
    if u_thread_c.is_file():
        replace_once(
            u_thread_c,
            "bool util_barrier_wait(util_barrier *barrier)\n"
            "{\n"
            "   mtx_lock(&barrier->mutex);\n\n"
            "   assert(barrier->waiters < barrier->count);\n"
            "   barrier->waiters++;\n\n"
            "   if (barrier->waiters < barrier->count) {\n"
            "      uint64_t sequence = barrier->sequence;\n\n"
            "      do {\n"
            "         cnd_wait(&barrier->condvar, &barrier->mutex);\n"
            "      } while (sequence == barrier->sequence);\n"
            "   } else {\n"
            "      barrier->waiters = 0;\n"
            "      barrier->sequence++;\n"
            "      cnd_broadcast(&barrier->condvar);\n"
            "   }\n\n"
            "   mtx_unlock(&barrier->mutex);\n\n"
            "   return true;\n"
            "}",
            "bool util_barrier_wait(util_barrier *barrier)\n"
            "{\n"
            "   bool serial = false;\n"
            "   mtx_lock(&barrier->mutex);\n\n"
            "   assert(barrier->waiters < barrier->count);\n"
            "   barrier->waiters++;\n\n"
            "   if (barrier->waiters < barrier->count) {\n"
            "      uint64_t sequence = barrier->sequence;\n\n"
            "      do {\n"
            "         cnd_wait(&barrier->condvar, &barrier->mutex);\n"
            "      } while (sequence == barrier->sequence);\n"
            "   } else {\n"
            "      barrier->waiters = 0;\n"
            "      barrier->sequence++;\n"
            "      cnd_broadcast(&barrier->condvar);\n"
            "      serial = true;\n"
            "   }\n\n"
            "   mtx_unlock(&barrier->mutex);\n\n"
            "   return serial;\n"
            "}",
            "return true only for serial thread in Windows util_barrier_wait",
        )

    u_queue_c = root / "src/util/u_queue.c"
    if u_queue_c.is_file():
        replace_once(
            u_queue_c,
            "static void\n"
            "util_queue_finish_execute(void *data, void *gdata, int num_thread)\n"
            "{\n"
            "   util_barrier *barrier = data;\n"
            "   if (util_barrier_wait(barrier))\n"
            "      util_barrier_destroy(barrier);\n"
            "}",
            "static void\n"
            "util_queue_finish_execute(void *data, void *gdata, int num_thread)\n"
            "{\n"
            "   util_barrier *barrier = data;\n"
            "   (void)util_barrier_wait(barrier);\n"
            "}",
            "never destroy stack util_barrier on worker threads inside util_queue_finish_execute",
        )
        replace_once(
            u_queue_c,
            "   queue->create_threads_on_demand = false;\n\n"
            "   fences = malloc(queue->num_threads * sizeof(*fences));\n"
            "   util_barrier_init(&barrier, queue->num_threads);\n\n"
            "   for (unsigned i = 0; i < queue->num_threads; ++i) {\n"
            "      util_queue_fence_init(&fences[i]);\n"
            "      util_queue_add_job_locked(queue, &barrier, &fences[i],\n"
            "                                util_queue_finish_execute, NULL, 0, true);\n"
            "   }\n"
            "   queue->create_threads_on_demand = true;\n"
            "   mtx_unlock(&queue->lock);\n\n"
            "   for (unsigned i = 0; i < queue->num_threads; ++i) {\n"
            "      util_queue_fence_wait(&fences[i]);\n"
            "      util_queue_fence_destroy(&fences[i]);\n"
            "   }\n\n"
            "   free(fences);",
            "   queue->create_threads_on_demand = false;\n\n"
            "   unsigned num_threads = queue->num_threads;\n"
            "   fences = malloc(num_threads * sizeof(*fences));\n"
            "   util_barrier_init(&barrier, num_threads);\n\n"
            "   for (unsigned i = 0; i < num_threads; ++i) {\n"
            "      util_queue_fence_init(&fences[i]);\n"
            "      util_queue_add_job_locked(queue, &barrier, &fences[i],\n"
            "                                util_queue_finish_execute, NULL, 0, true);\n"
            "   }\n"
            "   queue->create_threads_on_demand = true;\n"
            "   mtx_unlock(&queue->lock);\n\n"
            "   for (unsigned i = 0; i < num_threads; ++i) {\n"
            "      util_queue_fence_wait(&fences[i]);\n"
            "      util_queue_fence_destroy(&fences[i]);\n"
            "   }\n\n"
            "   util_barrier_destroy(&barrier);\n"
            "   free(fences);",
            "destroy util_barrier in util_queue_finish only after all worker fences complete",
        )

    # 23. DXGI 1.2 OfferResources / ReclaimResources purgeable backing + purged-stub cache rejection:
    #     - Reject already-purged stubs in fd_bo_cache_free (immediate GEM_CLOSE instead of re-caching).
    #     - Expose fd_bo_madvise / fd_bo_is_purgeable + fd_resource_offer / fd_resource_reclaim so
    #       DWM / DirectComposition offered 16 MB atlases become MSM_MADV_DONTNEED and are cleanly
    #       reclaimed or reallocated on pressure.
    fd_drmif_h = root / "src/freedreno/drm/freedreno_drmif.h"
    if fd_drmif_h.is_file():
        replace_once(
            fd_drmif_h,
            "bool fd_bo_is_cached(struct fd_bo *bo);\n",
            "bool fd_bo_is_cached(struct fd_bo *bo);\n"
            "int fd_bo_madvise(struct fd_bo *bo, int willneed);\n"
            "bool fd_bo_is_purgeable(struct fd_bo *bo);\n",
            "declare fd_bo_madvise and fd_bo_is_purgeable in freedreno_drmif.h",
        )
    if fd_bo_c.is_file():
        replace_once(
            fd_bo_c,
            "   return FD_BO_STATE_BUSY;\n}\n",
            "   return FD_BO_STATE_BUSY;\n}\n\n"
            "int\n"
            "fd_bo_madvise(struct fd_bo *bo, int willneed)\n"
            "{\n"
            "   if (!bo || !bo->funcs || !bo->funcs->madvise)\n"
            "      return willneed;\n"
            "   return bo->funcs->madvise(bo, willneed);\n"
            "}\n\n"
            "bool\n"
            "fd_bo_is_purgeable(struct fd_bo *bo)\n"
            "{\n"
            "   return bo && bo->handle != 0 && !bo->map &&\n"
            "          !(bo->alloc_flags & (FD_BO_SHARED | _FD_BO_NOSYNC)) &&\n"
            "          bo->size >= 65536u;\n"
            "}\n",
            "define fd_bo_madvise and fd_bo_is_purgeable in freedreno_bo.c",
        )
    if fd_cache_c.is_file():
        replace_once(
            fd_cache_c,
            "   if (bucket) {\n"
            "      struct timespec time;\n\n"
            "      bo->funcs->madvise(bo, false);\n",
            "   if (bucket) {\n"
            "      struct timespec time;\n\n"
            "      if (bo->funcs->madvise(bo, false) <= 0)\n"
            "         return -1;\n",
            "close already-purged BOs immediately in fd_bo_cache_free",
        )
    fd_rsc_h = root / "src/gallium/drivers/freedreno/freedreno_resource.h"
    if fd_rsc_h.is_file():
        replace_once(
            fd_rsc_h,
            "void fd_resource_debug_state(struct pipe_resource *prsc, void **bo, unsigned *batch_mask,\n"
            "                             int *write_batch, int *busy);\n",
            "void fd_resource_debug_state(struct pipe_resource *prsc, void **bo, unsigned *batch_mask,\n"
            "                             int *write_batch, int *busy);\n"
            "void fd_resource_offer(struct pipe_context *pctx, struct pipe_resource *prsc);\n"
            "bool fd_resource_reclaim(struct pipe_context *pctx, struct pipe_resource *prsc);\n",
            "declare fd_resource_offer and fd_resource_reclaim in freedreno_resource.h",
        )
    fd_rsc_c = root / "src/gallium/drivers/freedreno/freedreno_resource.c"
    if fd_rsc_c.is_file():
        replace_once(
            fd_rsc_c,
            "   *busy = fd_bo_cpu_prep(rsc->bo, NULL, FD_BO_PREP_WRITE | FD_BO_PREP_NOSYNC) != 0;\n}\n",
            "   *busy = fd_bo_cpu_prep(rsc->bo, NULL, FD_BO_PREP_WRITE | FD_BO_PREP_NOSYNC) != 0;\n}\n\n"
            "void\n"
            "fd_resource_offer(struct pipe_context *pctx, struct pipe_resource *prsc)\n"
            "{\n"
            "   if (!pctx || !prsc)\n"
            "      return;\n"
            "   pctx = threaded_context_unwrap_sync(pctx);\n"
            "   struct fd_context *ctx = fd_context(pctx);\n"
            "   struct fd_resource *rsc = fd_resource(prsc);\n"
            "   fd_context_access_begin(ctx);\n"
            "   if (rsc->bo && !(prsc->bind & (PIPE_BIND_SHARED | PIPE_BIND_SCANOUT)) &&\n"
            "       fd_bo_is_purgeable(rsc->bo)) {\n"
            "      fd_bo_madvise(rsc->bo, false);\n"
            "   }\n"
            "   fd_context_access_end(ctx);\n"
            "}\n\n"
            "bool\n"
            "fd_resource_reclaim(struct pipe_context *pctx, struct pipe_resource *prsc)\n"
            "{\n"
            "   if (!pctx || !prsc)\n"
            "      return false;\n"
            "   pctx = threaded_context_unwrap_sync(pctx);\n"
            "   struct fd_context *ctx = fd_context(pctx);\n"
            "   struct fd_resource *rsc = fd_resource(prsc);\n"
            "   bool discarded = false;\n"
            "   fd_context_access_begin(ctx);\n"
            "   if (rsc->bo && !(prsc->bind & (PIPE_BIND_SHARED | PIPE_BIND_SCANOUT)) &&\n"
            "       fd_bo_is_purgeable(rsc->bo)) {\n"
            "      if (fd_bo_madvise(rsc->bo, true) <= 0) {\n"
            "         uint32_t sz = fd_bo_size(rsc->bo);\n"
            "         rebind_resource(rsc);\n"
            "         realloc_bo(rsc, sz);\n"
            "         discarded = true;\n"
            "      }\n"
            "   }\n"
            "   fd_context_access_end(ctx);\n"
            "   return discarded;\n"
            "}\n",
            "add fd_resource_offer and fd_resource_reclaim for DXGI 1.2 purgeable surfaces",
        )

    # 24. DirectX 12 Feature Level 12_0 Hardware Support:
    #     - MSM_PARAM_VM_BIND / UBWC_SWIZZLE / MACROTILE_MODE / DRM_MSM_VM_BIND UAPI
    #     - ir3 ISA .rck (residency check) & .clp (shaderResourceMinLod) + NIR lowering passes
    #     - fdl6 sparse 64 KiB block shapes, miptail layout, and DDR bank-swizzled 4 KiB macrotiles
    #     - Turnip Vulkan 1.3 sparseBinding / sparseResidencyBuffer / sparseResidencyImage2D /
    #       sparseResidency2Samples / sparseResidency4Samples / sparseResidencyAliased /
    #       shaderResourceResidency / shaderResourceMinLod backed by SMMU-500 hardware PRR.
    msm_drm_h = root / "include/drm-uapi/msm_drm.h"
    if msm_drm_h.is_file():
        replace_once(
            msm_drm_h,
            "#define MSM_PARAM_HIGHEST_BANK_BIT 0x10 /* RO */\n",
            "#define MSM_PARAM_HIGHEST_BANK_BIT 0x10 /* RO */\n"
            "#define MSM_PARAM_RAYTRACING       0x11 /* RO */\n"
            "#define MSM_PARAM_UBWC_SWIZZLE     0x12 /* RO */\n"
            "#define MSM_PARAM_MACROTILE_MODE   0x13 /* RO */\n"
            "#define MSM_PARAM_UCHE_TRAP_BASE   0x14 /* RO */\n"
            "#define MSM_PARAM_VM_BIND          0x15 /* RO */\n",
            "add MSM_PARAM_UBWC_SWIZZLE / MACROTILE_MODE / VM_BIND to msm_drm.h",
        )
        replace_once(
            msm_drm_h,
            "#define DRM_MSM_SUBMITQUEUE_QUERY      0x0C\n",
            "#define DRM_MSM_SUBMITQUEUE_QUERY      0x0C\n"
            "#define DRM_MSM_VM_BIND                0x0D\n\n"
            "#define MSM_VM_BIND_OP_MAP             1u\n"
            "#define MSM_VM_BIND_OP_MAP_NULL        2u\n"
            "#define MSM_VM_BIND_OP_UNMAP           3u\n"
            "#define MSM_VM_BIND_OP_RESERVE         4u\n"
            "#define MSM_VM_BIND_OP_RELEASE         5u\n\n"
            "#define MSM_VM_BIND_FLAG_MAP_NULL      (1u << 0)\n"
            "#define MSM_VM_BIND_FLAG_READONLY      (1u << 1)\n\n"
            "struct drm_msm_vm_bind_op {\n"
            "\t__u32 op;\n"
            "\t__u32 handle;\n"
            "\t__u64 obj_offset;\n"
            "\t__u64 iova;\n"
            "\t__u64 range;\n"
            "\t__u32 flags;\n"
            "\t__u32 pad;\n"
            "};\n\n"
            "struct drm_msm_vm_bind {\n"
            "\t__u32 flags;\n"
            "\t__u32 nr_ops;\n"
            "\t__u64 ops;\n"
            "\t__u32 nr_in_syncobjs;\n"
            "\t__u32 nr_out_syncobjs;\n"
            "\t__u64 in_syncobjs;\n"
            "\t__u64 out_syncobjs;\n"
            "\t__u32 syncobj_stride;\n"
            "\t__u32 pad;\n"
            "};\n",
            "add DRM_MSM_VM_BIND structs and opcodes to msm_drm.h",
        )
        replace_once(
            msm_drm_h,
            "#define DRM_IOCTL_MSM_SUBMITQUEUE_QUERY  DRM_IOW (DRM_COMMAND_BASE + DRM_MSM_SUBMITQUEUE_QUERY, struct drm_msm_submitqueue_query)\n",
            "#define DRM_IOCTL_MSM_SUBMITQUEUE_QUERY  DRM_IOW (DRM_COMMAND_BASE + DRM_MSM_SUBMITQUEUE_QUERY, struct drm_msm_submitqueue_query)\n"
            "#define DRM_IOCTL_MSM_VM_BIND            DRM_IOWR(DRM_COMMAND_BASE + DRM_MSM_VM_BIND, struct drm_msm_vm_bind)\n",
            "add DRM_IOCTL_MSM_VM_BIND macro to msm_drm.h",
        )

    # 24a. ir3 ISA & compiler support for .rck (residency check) and .clp (min_lod clamp)
    ir3_h = root / "src/freedreno/ir3/ir3.h"
    if ir3_h.is_file():
        replace_once(
            ir3_h,
            "   IR3_INSTR_IMM_OFFSET = BIT(21),\n"
            "} ir3_instruction_flags;",
            "   IR3_INSTR_IMM_OFFSET = BIT(21),\n"
            "   /* (cat5/cat6) sparse residency check (.rck) */\n"
            "   IR3_INSTR_RCK = BIT(22),\n"
            "   /* (cat5) min LOD clamp (.clp) */\n"
            "   IR3_INSTR_CLP = BIT(23),\n"
            "} ir3_instruction_flags;",
            "add IR3_INSTR_RCK and IR3_INSTR_CLP to ir3.h",
        )

    ir3_print_c = root / "src/freedreno/ir3/ir3_print.c"
    if ir3_print_c.is_file():
        replace_once(
            ir3_print_c,
            "      if (instr->flags & IR3_INSTR_S2EN)\n"
            "         mesa_log_stream_printf(stream, \".s2en\");\n",
            "      if (instr->flags & IR3_INSTR_S2EN)\n"
            "         mesa_log_stream_printf(stream, \".s2en\");\n"
            "      if (instr->flags & IR3_INSTR_RCK)\n"
            "         mesa_log_stream_printf(stream, \".rck\");\n"
            "      if (instr->flags & IR3_INSTR_CLP)\n"
            "         mesa_log_stream_printf(stream, \".clp\");\n",
            "print .rck and .clp flags in ir3_print.c",
        )

    cat5_xml = root / "src/freedreno/isa/ir3-cat5.xml"
    if cat5_xml.is_file():
        replace_once(
            cat5_xml,
            "\t<display>\n"
            "\t\t{SY}{JP}{NAME}{3D}{A}{O}{P}{SV}{1D} {TYPE}({WRMASK}){DST_HALF}{DST}{SRC1}{SRC2}{SAMP}{TEX}\n"
            "\t</display>",
            "\t<display>\n"
            "\t\t{SY}{JP}{NAME}{3D}{A}{O}{P}{SV}{1D}{CLP}{RCK} {TYPE}({WRMASK}){DST_HALF}{DST}{SRC1}{SRC2}{SAMP}{TEX}\n"
            "\t</display>",
            "display {CLP}{RCK} in #instruction-cat5",
        )
        replace_once(
            cat5_xml,
            "\t<field name=\"SRC2\" low=\"9\" high=\"16\" type=\"#cat5-src2\">\n"
            "\t\t<param name=\"NUM_SRC\"/>\n"
            "\t\t<param name=\"HALF\"/>\n"
            "\t\t<param name=\"O\"/>\n"
            "\t\t<param name=\"SRC2_IMM_OFFSET\"/>\n"
            "\t</field>",
            "\t<field name=\"SRC2\" low=\"9\" high=\"16\" type=\"#cat5-src2\">\n"
            "\t\t<param name=\"NUM_SRC\"/>\n"
            "\t\t<param name=\"HALF\"/>\n"
            "\t\t<param name=\"O\"/>\n"
            "\t\t<param name=\"CLP\"/>\n"
            "\t\t<param name=\"SRC2_IMM_OFFSET\"/>\n"
            "\t</field>",
            "pass CLP param to #cat5-src2",
        )
        replace_once(
            cat5_xml,
            "\t<derived name=\"P\" expr=\"#false\" type=\"bool\" display=\"\"/>\n"
            "\t<derived name=\"1D\" expr=\"#false\" type=\"bool\" display=\"\"/>\n"
            "</bitset>",
            "\t<derived name=\"P\" expr=\"#false\" type=\"bool\" display=\"\"/>\n"
            "\t<derived name=\"1D\" expr=\"#false\" type=\"bool\" display=\"\"/>\n"
            "\t<derived name=\"RCK\" expr=\"#cat5-is-rck\" type=\"bool\" display=\".rck\"/>\n"
            "</bitset>",
            "add derived RCK to #instruction-cat5",
        )
        replace_once(
            cat5_xml,
            "\t\t<display>\n"
            "\t\t\t{SY}{JP}{NAME}{3D}{A}{O}{P}{SV}{S2EN}{UNIFORM}{NONUNIFORM}{BASE}{1D} {TYPE}({WRMASK}){DST_HALF}{DST}{SRC1}{SRC2}{SRC3}{A1}\n"
            "\t\t</display>",
            "\t\t<display>\n"
            "\t\t\t{SY}{JP}{NAME}{3D}{A}{O}{P}{SV}{S2EN}{UNIFORM}{NONUNIFORM}{BASE}{1D}{CLP}{RCK} {TYPE}({WRMASK}){DST_HALF}{DST}{SRC1}{SRC2}{SRC3}{A1}\n"
            "\t\t</display>",
            "display {CLP}{RCK} in #instruction-cat5-tex-base override",
        )
        replace_once(
            cat5_xml,
            "<bitset name=\"#instruction-cat5-tex\" extends=\"#instruction-cat5-tex-base\">\n"
            "\t<pattern pos=\"18\">0</pattern>\n"
            "\t<field name=\"SV\" pos=\"50\" type=\"bool\" display=\".s\"/>\n"
            "\t<field name=\"P\" pos=\"53\" type=\"bool\" display=\".p\"/>\n\n"
            "\t<encode>\n"
            "\t\t<map name=\"SV\">!!(src->flags &amp; IR3_INSTR_S)</map>\n"
            "\t\t<map name=\"P\">!!(src->flags &amp; IR3_INSTR_P)</map>\n"
            "\t</encode>\n"
            "</bitset>",
            "<bitset name=\"#instruction-cat5-tex\" extends=\"#instruction-cat5-tex-base\">\n"
            "\t<field name=\"CLP\" pos=\"18\" type=\"bool\" display=\".clp\"/>\n"
            "\t<field name=\"SV\" pos=\"50\" type=\"bool\" display=\".s\"/>\n"
            "\t<field name=\"P\" pos=\"53\" type=\"bool\" display=\".p\"/>\n\n"
            "\t<encode>\n"
            "\t\t<map name=\"CLP\">!!(src->flags &amp; IR3_INSTR_CLP)</map>\n"
            "\t\t<map name=\"SV\">!!(src->flags &amp; IR3_INSTR_S)</map>\n"
            "\t\t<map name=\"P\">!!(src->flags &amp; IR3_INSTR_P)</map>\n"
            "\t</encode>\n"
            "</bitset>",
            "encode CLP bit 18 in #instruction-cat5-tex",
        )
        replace_once(
            cat5_xml,
            "\t<field name=\"1D\" pos=\"18\" type=\"bool_inv\" display=\".1d\"/>\n",
            "\t<derived name=\"CLP\" expr=\"#false\" type=\"bool\" display=\"\"/>\n"
            "\t<field name=\"1D\" pos=\"18\" type=\"bool_inv\" display=\".1d\"/>\n",
            "define CLP=false in isam",
        )
        replace_once(
            cat5_xml,
            "<bitset name=\"#instruction-cat5-brcst\" extends=\"#instruction-cat5\">\n"
            "\t<pattern pos=\"18\">0</pattern>\n"
            "\t<pattern pos=\"50\">0</pattern>\n"
            "</bitset>",
            "<bitset name=\"#instruction-cat5-brcst\" extends=\"#instruction-cat5\">\n"
            "\t<pattern pos=\"18\">0</pattern>\n"
            "\t<pattern pos=\"50\">0</pattern>\n"
            "\t<derived name=\"CLP\" expr=\"#false\" type=\"bool\" display=\"\"/>\n"
            "</bitset>",
            "define CLP=false in #instruction-cat5-brcst",
        )
        replace_once(
            cat5_xml,
            "<bitset name=\"#cat5-src2\" size=\"8\">\n"
            "\t<override>\n"
            "\t\t<expr>{O} || ({NUM_SRC} > 1)</expr>",
            "<bitset name=\"#cat5-src2\" size=\"8\">\n"
            "\t<override>\n"
            "\t\t<expr>{O} || {CLP} || ({NUM_SRC} > 1)</expr>",
            "enable #cat5-src2 when CLP is set",
        )
        replace_once(
            cat5_xml,
            "<bitset name=\"#cat5-type\" size=\"3\">\n"
            "\t<display/>\n"
            "\t<override>\n"
            "\t\t<expr>{HAS_TYPE}</expr>\n"
            "\t\t<display>\n"
            "\t\t\t({TYPE})\n"
            "\t\t</display>\n"
            "\t</override>\n"
            "\t<field name=\"TYPE\" low=\"0\" high=\"2\" type=\"#type\"/>\n"
            "\t<encode type=\"struct ir3_instruction *\">\n"
            "\t\t<!--\n"
            "\t\t\tNormally we only encode fields that have visible impact on\n"
            "\t\t\tthe decoded disasm, but the type field is one of those\n"
            "\t\t\tspecial exceptions\n"
            "\t\t -->\n"
            "\t\t<map name=\"TYPE\" force=\"true\">src->cat5.type</map>\n"
            "\t</encode>\n"
            "</bitset>",
            "<bitset name=\"#cat5-type\" size=\"3\">\n"
            "\t<display/>\n"
            "\t<override>\n"
            "\t\t<expr>{HAS_TYPE} &amp;&amp; {TYPE} != 7</expr>\n"
            "\t\t<display>\n"
            "\t\t\t({TYPE})\n"
            "\t\t</display>\n"
            "\t</override>\n"
            "\t<field name=\"TYPE\" low=\"0\" high=\"2\" type=\"#type\"/>\n"
            "\t<encode type=\"struct ir3_instruction *\">\n"
            "\t\t<!--\n"
            "\t\t\tNormally we only encode fields that have visible impact on\n"
            "\t\t\tthe decoded disasm, but the type field is one of those\n"
            "\t\t\tspecial exceptions\n"
            "\t\t -->\n"
            "\t\t<map name=\"TYPE\" force=\"true\">(src->flags &amp; IR3_INSTR_RCK) ? 7 : src->cat5.type</map>\n"
            "\t</encode>\n"
            "</bitset>",
            "encode cat5 RCK as TYPE=7 in #cat5-type",
        )
        replace_once(
            cat5_xml,
            "<bitset name=\"#cat5-src3\" size=\"8\">",
            "<expr name=\"#cat5-is-rck\">\n"
            "\t{TYPE} == 7\n"
            "</expr>\n\n"
            "<bitset name=\"#cat5-src3\" size=\"8\">",
            "add #cat5-is-rck expr to ir3-cat5.xml",
        )

    cat6_xml = root / "src/freedreno/isa/ir3-cat6.xml"
    if cat6_xml.is_file():
        replace_once(
            cat6_xml,
            "\t<field   low=\"12\" high=\"13\" name=\"TYPE_SIZE_MINUS_ONE\" type=\"uint\"/>\n"
            "\t<pattern pos=\"40\"          >0</pattern>\n"
            "\t<encode>\n"
            "\t\t<map name=\"MODE\">extract_cat6_DESC_MODE(src)</map>\n"
            "\t\t<map name=\"TYPE_SIZE_MINUS_ONE\">src->cat6.iim_val - 1</map>\n"
            "\t\t<map name=\"BINDLESS\">!!(src->flags &amp; IR3_INSTR_B)</map>\n"
            "\t\t<map name=\"BASE\">src</map>\n"
            "\t</encode>\n"
            "</bitset>\n\n"
            "<bitset name=\"#instruction-cat6-a6xx\" extends=\"#instruction-cat6-a6xx-base\">\n"
            "\t<pattern  low=\"4\"  high=\"5\" >00</pattern>\n"
            "\t<pattern  low=\"54\" high=\"58\">00000</pattern>\n"
            "</bitset>",
            "\t<field   low=\"12\" high=\"13\" name=\"TYPE_SIZE_MINUS_ONE\" type=\"uint\"/>\n"
            "\t<encode>\n"
            "\t\t<map name=\"MODE\">extract_cat6_DESC_MODE(src)</map>\n"
            "\t\t<map name=\"TYPE_SIZE_MINUS_ONE\">src->cat6.iim_val - 1</map>\n"
            "\t\t<map name=\"BINDLESS\">!!(src->flags &amp; IR3_INSTR_B)</map>\n"
            "\t\t<map name=\"RCK\">!!(src->flags &amp; IR3_INSTR_RCK)</map>\n"
            "\t\t<map name=\"BASE\">src</map>\n"
            "\t</encode>\n"
            "</bitset>\n\n"
            "<bitset name=\"#instruction-cat6-a6xx\" extends=\"#instruction-cat6-a6xx-base\">\n"
            "\t<pattern  low=\"4\"  high=\"5\" >00</pattern>\n"
            "\t<pattern  low=\"54\" high=\"58\">00000</pattern>\n"
            "\t<pattern  pos=\"40\">0</pattern>\n"
            "</bitset>",
            "move bit 40 pattern from a6xx-base to a6xx and map RCK in ir3-cat6.xml",
        )
        replace_once(
            cat6_xml,
            "\t<display>\n"
            "\t\t{SY}{JP}{NAME}.{TYPED}.{D}d.{TYPE}.{TYPE_SIZE}.{MODE}{BASE} {TYPE_HALF}{SRC1}, {SRC2}{OFFSET}, {SSBO}\n"
            "\t</display>\n\n"
            "\t<derived name=\"D\" expr=\"#cat6-d\" type=\"uint\"/>\n"
            "\t<derived name=\"TRUE\" expr=\"#true\" type=\"bool\"/>\n"
            "\t<derived name=\"OFFSET\" type=\"uoffset\" expr=\"#zero\" display=\"\"/>\n\n"
            "\t<field   low=\"9\"  high=\"10\" name=\"D_MINUS_ONE\" type=\"uint\"/>\n"
            "\t<field   pos=\"11\"           name=\"TYPED\" type=\"#cat6-typed\"/>\n"
            "\t<pattern low=\"20\" high=\"22\">110</pattern>\n"
            "\t<field   low=\"24\" high=\"31\" name=\"SRC2\" type=\"#reg-gpr\"/>\n"
            "\t<field   low=\"32\" high=\"39\" name=\"SRC1\" type=\"#reg-gpr\"/>",
            "\t<display>\n"
            "\t\t{SY}{JP}{NAME}.{TYPED}.{D}d.{TYPE}{RCK}.{TYPE_SIZE}.{MODE}{BASE} {TYPE_HALF}{SRC1}, {SRC2}{OFFSET}, {SSBO}\n"
            "\t</display>\n\n"
            "\t<derived name=\"D\" expr=\"#cat6-d\" type=\"uint\"/>\n"
            "\t<derived name=\"TRUE\" expr=\"#true\" type=\"bool\"/>\n"
            "\t<derived name=\"OFFSET\" type=\"uoffset\" expr=\"#zero\" display=\"\"/>\n\n"
            "\t<field   low=\"9\"  high=\"10\" name=\"D_MINUS_ONE\" type=\"uint\"/>\n"
            "\t<field   pos=\"11\"           name=\"TYPED\" type=\"#cat6-typed\"/>\n"
            "\t<pattern low=\"20\" high=\"22\">110</pattern>\n"
            "\t<field   low=\"24\" high=\"31\" name=\"SRC2\" type=\"#reg-gpr\"/>\n"
            "\t<field   low=\"32\" high=\"39\" name=\"SRC1\" type=\"#reg-gpr\"/>\n"
            "\t<field   pos=\"40\"           name=\"RCK\" type=\"bool\" display=\".rck\"/>",
            "add RCK bit 40 field to #instruction-cat6-a6xx-ibo-base",
        )

    ir3_nir_c = root / "src/freedreno/ir3/ir3_nir.c"
    if ir3_nir_c.is_file():
        replace_once(
            ir3_nir_c,
            "void\n"
            "ir3_finalize_nir(struct ir3_compiler *compiler, nir_shader *s)",
            "static bool\n"
            "ir3_nir_lower_sparse_residency_cb(nir_builder *b, nir_intrinsic_instr *instr,\n"
            "                                  void *data)\n"
            "{\n"
            "   b->cursor = nir_before_instr(&instr->instr);\n\n"
            "   nir_def *def;\n"
            "   switch (instr->intrinsic) {\n"
            "   case nir_intrinsic_is_sparse_texels_resident:\n"
            "      def = nir_ieq_imm(b, instr->src[0].ssa, 0);\n"
            "      break;\n"
            "   case nir_intrinsic_sparse_residency_code_and:\n"
            "      def = nir_ior(b, instr->src[0].ssa, instr->src[1].ssa);\n"
            "      break;\n"
            "   default:\n"
            "      return false;\n"
            "   }\n\n"
            "   nir_def_rewrite_uses(&instr->def, def);\n"
            "   return true;\n"
            "}\n\n"
            "static bool\n"
            "ir3_nir_lower_sparse_residency(nir_shader *shader)\n"
            "{\n"
            "   return nir_shader_intrinsics_pass(\n"
            "      shader, ir3_nir_lower_sparse_residency_cb,\n"
            "      nir_metadata_control_flow, NULL);\n"
            "}\n\n"
            "static bool\n"
            "ir3_nir_min_lod_workaround_cb(nir_builder *b, nir_instr *instr, void *_data)\n"
            "{\n"
            "   if (instr->type != nir_instr_type_tex)\n"
            "      return false;\n\n"
            "   nir_tex_instr *tex = nir_instr_as_tex(instr);\n"
            "   int src_idx = nir_tex_instr_src_index(tex, nir_tex_src_min_lod);\n"
            "   if (src_idx < 0)\n"
            "      return false;\n\n"
            "   b->cursor = nir_before_instr(&tex->instr);\n\n"
            "   unsigned num_srcs = 0;\n"
            "   for (unsigned i = 0; i < tex->num_srcs; i++) {\n"
            "      if (tex->src[i].src_type == nir_tex_src_texture_deref ||\n"
            "          tex->src[i].src_type == nir_tex_src_texture_handle ||\n"
            "          tex->src[i].src_type == nir_tex_src_texture_offset)\n"
            "         num_srcs++;\n"
            "   }\n\n"
            "   nir_tex_instr *q = nir_tex_instr_create(b->shader, num_srcs);\n"
            "   q->op = nir_texop_query_levels;\n"
            "   q->sampler_dim = tex->sampler_dim;\n"
            "   q->is_array = tex->is_array;\n"
            "   q->dest_type = nir_type_uint32;\n"
            "   q->texture_index = tex->texture_index;\n"
            "   q->texture_non_uniform = tex->texture_non_uniform;\n"
            "   unsigned dst_src = 0;\n"
            "   for (unsigned i = 0; i < tex->num_srcs; i++) {\n"
            "      if (tex->src[i].src_type == nir_tex_src_texture_deref ||\n"
            "          tex->src[i].src_type == nir_tex_src_texture_handle ||\n"
            "          tex->src[i].src_type == nir_tex_src_texture_offset) {\n"
            "         q->src[dst_src].src_type = tex->src[i].src_type;\n"
            "         q->src[dst_src].src = nir_src_for_ssa(tex->src[i].src.ssa);\n"
            "         dst_src++;\n"
            "      }\n"
            "   }\n"
            "   nir_def_init(&q->instr, &q->def, 1, 32);\n"
            "   nir_builder_instr_insert(b, &q->instr);\n\n"
            "   nir_def *src = tex->src[src_idx].src.ssa;\n"
            "   src = nir_fmin(b, src, nir_i2fN(b, nir_iadd_imm(b, &q->def, -1),\n"
            "                                   src->bit_size));\n"
            "   nir_src_rewrite(&tex->src[src_idx].src, src);\n\n"
            "   return true;\n"
            "}\n\n"
            "static bool\n"
            "ir3_nir_min_lod_workaround(nir_shader *shader)\n"
            "{\n"
            "   return nir_shader_instructions_pass(\n"
            "      shader, ir3_nir_min_lod_workaround_cb,\n"
            "      nir_metadata_control_flow, NULL);\n"
            "}\n\n"
            "void\n"
            "ir3_finalize_nir(struct ir3_compiler *compiler, nir_shader *s)",
            "add ir3_nir_lower_sparse_residency and ir3_nir_min_lod_workaround",
        )
        replace_once(
            ir3_nir_c,
            "   OPT_V(s, nir_lower_is_helper_invocation);\n",
            "   OPT_V(s, nir_lower_is_helper_invocation);\n"
            "   OPT_V(s, ir3_nir_lower_sparse_residency);\n"
            "   OPT_V(s, ir3_nir_min_lod_workaround);\n",
            "invoke sparse residency and min_lod lowering passes in ir3_finalize_nir",
        )

    ir3_prefetch_c = root / "src/freedreno/ir3/ir3_nir_lower_tex_prefetch.c"
    if ir3_prefetch_c.is_file():
        replace_once(
            ir3_prefetch_c,
            "          has_src(tex, nir_tex_src_texture_offset) ||\n"
            "          has_src(tex, nir_tex_src_sampler_offset))\n",
            "          has_src(tex, nir_tex_src_texture_offset) ||\n"
            "          has_src(tex, nir_tex_src_sampler_offset) ||\n"
            "          has_src(tex, nir_tex_src_min_lod) ||\n"
            "          tex->is_sparse)\n",
            "skip tex prefetch for sparse or min_lod texture ops",
        )

    ir3_image_c = root / "src/freedreno/ir3/ir3_image.c"
    if ir3_image_c.is_file():
        replace_once(
            ir3_image_c,
            "   case nir_intrinsic_image_load:\n"
            "   case nir_intrinsic_bindless_image_load:\n",
            "   case nir_intrinsic_image_load:\n"
            "   case nir_intrinsic_image_sparse_load:\n"
            "   case nir_intrinsic_bindless_image_load:\n"
            "   case nir_intrinsic_bindless_image_sparse_load:\n",
            "handle image_sparse_load in ir3_get_type_for_image_intrinsic",
        )

    ir3_a6xx_c = root / "src/freedreno/ir3/ir3_a6xx.c"
    if ir3_a6xx_c.is_file():
        replace_once(
            ir3_a6xx_c,
            "static void\n"
            "emit_intrinsic_load_image(struct ir3_context *ctx, nir_intrinsic_instr *intr,\n"
            "                          struct ir3_instruction **dst)\n"
            "{\n"
            "   struct ir3_block *b = ctx->block;\n"
            "   struct ir3_instruction *ldib;\n"
            "   struct ir3_instruction *const *coords = ir3_get_src(ctx, &intr->src[1]);\n"
            "   unsigned ncoords = ir3_get_image_coords(intr, NULL);\n\n"
            "   ldib = ir3_LDIB(b, ir3_image_to_ibo(ctx, intr->src[0]), 0,\n"
            "                   ir3_create_collect(b, coords, ncoords), 0,\n"
            "                   create_immed(b, 0), 0);\n"
            "   ldib->dsts[0]->wrmask = MASK(intr->num_components);\n"
            "   ldib->cat6.iim_val = intr->num_components;\n"
            "   ldib->cat6.d = ncoords;\n"
            "   ldib->cat6.type = ir3_get_type_for_image_intrinsic(intr);\n"
            "   ldib->cat6.typed = true;\n"
            "   ldib->barrier_class = IR3_BARRIER_IMAGE_R;\n"
            "   ldib->barrier_conflict = IR3_BARRIER_IMAGE_W;\n"
            "   ir3_handle_bindless_cat6(ldib, intr->src[0]);\n"
            "   ir3_handle_nonuniform(ldib, intr);\n\n"
            "   ir3_split_dest(b, dst, ldib, 0, intr->num_components);\n"
            "}",
            "static void\n"
            "emit_intrinsic_load_image(struct ir3_context *ctx, nir_intrinsic_instr *intr,\n"
            "                          struct ir3_instruction **dst)\n"
            "{\n"
            "   struct ir3_block *b = ctx->block;\n"
            "   struct ir3_instruction *ldib;\n"
            "   struct ir3_instruction *const *coords = ir3_get_src(ctx, &intr->src[1]);\n"
            "   unsigned ncoords = ir3_get_image_coords(intr, NULL);\n"
            "   bool is_sparse = intr->intrinsic == nir_intrinsic_image_sparse_load ||\n"
            "                    intr->intrinsic == nir_intrinsic_bindless_image_sparse_load;\n"
            "   unsigned num_components = intr->num_components - (is_sparse ? 1 : 0);\n\n"
            "   ldib = ir3_LDIB(b, ir3_image_to_ibo(ctx, intr->src[0]), 0,\n"
            "                   ir3_create_collect(b, coords, ncoords), 0,\n"
            "                   create_immed(b, 0), 0);\n"
            "   ldib->dsts[0]->wrmask = MASK(num_components);\n"
            "   ldib->cat6.iim_val = num_components;\n"
            "   ldib->cat6.d = ncoords;\n"
            "   ldib->cat6.type = ir3_get_type_for_image_intrinsic(intr);\n"
            "   ldib->cat6.typed = true;\n"
            "   ldib->barrier_class = IR3_BARRIER_IMAGE_R;\n"
            "   ldib->barrier_conflict = IR3_BARRIER_IMAGE_W;\n"
            "   ir3_handle_bindless_cat6(ldib, intr->src[0]);\n"
            "   ir3_handle_nonuniform(ldib, intr);\n\n"
            "   ir3_split_dest(b, dst, ldib, 0, num_components);\n\n"
            "   if (is_sparse) {\n"
            "      struct ir3_instruction *rck =\n"
            "         ir3_LDIB(b, ir3_image_to_ibo(ctx, intr->src[0]), 0,\n"
            "                  ir3_create_collect(b, coords, ncoords), 0,\n"
            "                  create_immed(b, 0), 0);\n"
            "      rck->dsts[0]->wrmask = 0b1;\n"
            "      rck->cat6.iim_val = 1;\n"
            "      rck->cat6.d = ncoords;\n"
            "      rck->cat6.type = TYPE_U32;\n"
            "      rck->cat6.typed = true;\n"
            "      rck->flags |= IR3_INSTR_RCK;\n"
            "      ir3_handle_bindless_cat6(rck, intr->src[0]);\n"
            "      ir3_handle_nonuniform(rck, intr);\n"
            "      dst[num_components] = rck;\n"
            "   }\n"
            "}",
            "emit ldib.rck for sparse image loads in ir3_a6xx.c",
        )

    ir3_comp_c = root / "src/freedreno/ir3/ir3_compiler_nir.c"
    if ir3_comp_c.is_file():
        replace_once(
            ir3_comp_c,
            "   sam = emit_sam(ctx, OPC_ISAM, info, type, 0b1111,\n"
            "                  ir3_create_collect(b, coords, ncoords), NULL);\n\n"
            "   ir3_handle_nonuniform(sam, intr);\n\n"
            "   sam->barrier_class = IR3_BARRIER_IMAGE_R;\n"
            "   sam->barrier_conflict = IR3_BARRIER_IMAGE_W;\n\n"
            "   ir3_split_dest(b, dst, sam, 0, 4);\n"
            "}",
            "   bool is_sparse = intr->intrinsic == nir_intrinsic_image_sparse_load ||\n"
            "                    intr->intrinsic == nir_intrinsic_bindless_image_sparse_load;\n"
            "   unsigned num_components = intr->num_components - (is_sparse ? 1 : 0);\n"
            "   sam = emit_sam(ctx, OPC_ISAM, info, type, MASK(num_components),\n"
            "                  ir3_create_collect(b, coords, ncoords), NULL);\n\n"
            "   ir3_handle_nonuniform(sam, intr);\n\n"
            "   sam->barrier_class = IR3_BARRIER_IMAGE_R;\n"
            "   sam->barrier_conflict = IR3_BARRIER_IMAGE_W;\n\n"
            "   ir3_split_dest(b, dst, sam, 0, num_components);\n\n"
            "   if (is_sparse) {\n"
            "      struct ir3_instruction *rck =\n"
            "         emit_sam(ctx, OPC_ISAM, info, TYPE_U32, 0b1,\n"
            "                  ir3_create_collect(b, coords, ncoords), NULL);\n"
            "      ir3_handle_nonuniform(rck, intr);\n"
            "      rck->flags |= IR3_INSTR_RCK;\n"
            "      dst[num_components] = rck;\n"
            "   }\n"
            "}",
            "emit isam.rck for sparse image loads in ir3_compiler_nir.c",
        )
        replace_once(
            ir3_comp_c,
            "   case nir_intrinsic_image_load:\n"
            "   case nir_intrinsic_bindless_image_load:\n"
            "      emit_intrinsic_load_image(ctx, intr, dst);\n"
            "      break;",
            "   case nir_intrinsic_image_load:\n"
            "   case nir_intrinsic_image_sparse_load:\n"
            "   case nir_intrinsic_bindless_image_load:\n"
            "   case nir_intrinsic_bindless_image_sparse_load:\n"
            "      emit_intrinsic_load_image(ctx, intr, dst);\n"
            "      break;",
            "wire image_sparse_load intrinsics in ir3_compiler_nir.c",
        )
        replace_once(
            ir3_comp_c,
            "   struct ir3_instruction **dst, *sam, *src0[12], *src1[4];\n"
            "   struct ir3_instruction *const *coord, *const *off, *const *ddx, *const *ddy;\n"
            "   struct ir3_instruction *lod, *compare, *proj, *sample_index;\n"
            "   struct tex_src_info info = {0};\n"
            "   bool has_bias = false, has_lod = false, has_proj = false, has_off = false;\n"
            "   unsigned i, coords, flags, ncomp;\n"
            "   unsigned nsrc0 = 0, nsrc1 = 0;\n"
            "   type_t type;\n"
            "   opc_t opc = 0;\n\n"
            "   ncomp = tex->def.num_components;\n\n"
            "   coord = off = ddx = ddy = NULL;\n"
            "   lod = proj = compare = sample_index = NULL;\n\n"
            "   dst = ir3_get_def(ctx, &tex->def, ncomp);",
            "   struct ir3_instruction **dst, *sam, *src0[12], *src1[6];\n"
            "   struct ir3_instruction *const *coord, *const *off, *const *ddx, *const *ddy;\n"
            "   struct ir3_instruction *lod, *compare, *proj, *sample_index, *min_lod;\n"
            "   struct tex_src_info info = {0};\n"
            "   bool has_bias = false, has_lod = false, has_proj = false, has_off = false;\n"
            "   bool has_min_lod = false;\n"
            "   unsigned i, coords, flags, ncomp;\n"
            "   unsigned nsrc0 = 0, nsrc1 = 0;\n"
            "   type_t type;\n"
            "   opc_t opc = 0;\n\n"
            "   ncomp = tex->def.num_components;\n\n"
            "   coord = off = ddx = ddy = NULL;\n"
            "   lod = proj = compare = sample_index = min_lod = NULL;\n\n"
            "   dst = ir3_get_def(ctx, &tex->def, ncomp);\n"
            "   if (tex->is_sparse)\n"
            "      ncomp--;",
            "prepare emit_tex for min_lod and is_sparse",
        )
        replace_once(
            ir3_comp_c,
            "      case nir_tex_src_ms_index:\n"
            "         sample_index = ir3_get_src(ctx, &tex->src[i].src)[0];\n"
            "         break;",
            "      case nir_tex_src_ms_index:\n"
            "         sample_index = ir3_get_src(ctx, &tex->src[i].src)[0];\n"
            "         break;\n"
            "      case nir_tex_src_min_lod:\n"
            "         min_lod = ir3_get_src(ctx, &tex->src[i].src)[0];\n"
            "         has_min_lod = true;\n"
            "         break;",
            "collect nir_tex_src_min_lod in emit_tex",
        )
        replace_once(
            ir3_comp_c,
            "   if (has_off | has_lod | has_bias) {\n"
            "      if (has_off) {\n"
            "         unsigned off_coords = coords;\n"
            "         if (tex->sampler_dim == GLSL_SAMPLER_DIM_CUBE)\n"
            "            off_coords--;\n"
            "         for (i = 0; i < off_coords; i++)\n"
            "            src1[nsrc1++] = off[i];\n"
            "         if (off_coords < 2)\n"
            "            src1[nsrc1++] = create_immed_typed(b, fui(0.0), coord_pad_type);\n"
            "         flags |= IR3_INSTR_O;\n"
            "      }\n\n"
            "      if (has_lod | has_bias)\n"
            "         src1[nsrc1++] = lod;\n"
            "   }",
            "   if (has_off | has_lod | has_bias | has_min_lod) {\n"
            "      if (has_off) {\n"
            "         unsigned off_coords = coords;\n"
            "         if (tex->sampler_dim == GLSL_SAMPLER_DIM_CUBE)\n"
            "            off_coords--;\n"
            "         for (i = 0; i < off_coords; i++)\n"
            "            src1[nsrc1++] = off[i];\n"
            "         if (off_coords < 2)\n"
            "            src1[nsrc1++] = create_immed_typed(b, fui(0.0), coord_pad_type);\n"
            "         flags |= IR3_INSTR_O;\n"
            "      }\n\n"
            "      if (has_lod | has_bias)\n"
            "         src1[nsrc1++] = lod;\n\n"
            "      if (has_min_lod) {\n"
            "         src1[nsrc1++] = min_lod;\n"
            "         flags |= IR3_INSTR_CLP;\n"
            "      }\n"
            "   }",
            "emit min_lod operand and IR3_INSTR_CLP in emit_tex",
        )
        replace_once(
            ir3_comp_c,
            "   } else {\n"
            "      info.flags |= flags;\n"
            "      sam = emit_sam(ctx, opc, info, type, MASK(ncomp), col0, col1);\n"
            "   }\n",
            "   } else {\n"
            "      info.flags |= flags;\n"
            "      sam = emit_sam(ctx, opc, info, type, MASK(ncomp), col0, col1);\n"
            "   }\n\n"
            "   if (tex->is_sparse) {\n"
            "      info.flags |= flags;\n"
            "      struct ir3_instruction *rck =\n"
            "         emit_sam(ctx, opc, info, TYPE_U32, MASK(1), col0, col1);\n"
            "      rck->flags |= IR3_INSTR_RCK;\n"
            "      dst[ncomp] = rck;\n"
            "   }\n",
            "emit cat5 .rck instruction for sparse tex ops in emit_tex",
        )

    # 24b. fdl sparse 64 KiB block shapes, miptail layout, and DDR bank-swizzled 4 KiB macrotile helpers
    fdl_h = root / "src/freedreno/fdl/freedreno_layout.h"
    if fdl_h.is_file():
        replace_once(
            fdl_h,
            "   bool ubwc : 1;\n"
            "   bool layer_first : 1; /* see above description */\n"
            "   bool tile_all : 1;\n",
            "   bool ubwc : 1;\n"
            "   bool layer_first : 1; /* see above description */\n"
            "   bool tile_all : 1;\n"
            "   bool sparse : 1;\n"
            "   uint32_t mip_tail_first_lod;\n",
            "add sparse and mip_tail_first_lod fields to struct fdl_layout",
        )
        replace_once(
            fdl_h,
            "void fdl6_get_ubwc_blockwidth(const struct fdl_layout *layout,\n"
            "                              uint32_t *blockwidth, uint32_t *blockheight);\n",
            "void fdl6_get_ubwc_blockwidth(const struct fdl_layout *layout,\n"
            "                              uint32_t *blockwidth, uint32_t *blockheight);\n\n"
            "static inline uint32_t\n"
            "fdl_sparse_miptail_offset(const struct fdl_layout *layout)\n"
            "{\n"
            "   assert(layout->layer_first);\n"
            "   if (layout->mip_tail_first_lod == layout->mip_levels)\n"
            "      return layout->layer_size + layout->slices[0].offset;\n"
            "   return layout->slices[layout->mip_tail_first_lod].offset;\n"
            "}\n\n"
            "static inline uint32_t\n"
            "fdl_sparse_miptail_size(const struct fdl_layout *layout)\n"
            "{\n"
            "   assert(layout->layer_first);\n"
            "   if (layout->mip_tail_first_lod == layout->mip_levels)\n"
            "      return 0;\n"
            "   return layout->layer_size -\n"
            "          (layout->slices[layout->mip_tail_first_lod].offset -\n"
            "           layout->slices[0].offset);\n"
            "}\n\n"
            "void fdl_get_sparse_block_size(enum pipe_format format, uint32_t nr_samples,\n"
            "                               uint32_t *blockwidth, uint32_t *blockheight);\n"
            "void fdl6_get_ubwc_macrotile_size(const struct fdl_layout *layout,\n"
            "                                  uint32_t *macrotile_width,\n"
            "                                  uint32_t *macrotile_height);\n"
            "uint32_t fdl6_get_bank_mask(const struct fdl_layout *layout, unsigned miplevel,\n"
            "                            unsigned highest_bank_bit, unsigned bank_swizzle_levels);\n",
            "declare sparse miptail, block size, macrotile, and bank mask helpers in freedreno_layout.h",
        )

    fdl_c = root / "src/freedreno/fdl/freedreno_layout.c"
    if fdl_c.is_file():
        fdl_c_txt = fdl_c.read_text()
        if "fdl_get_sparse_block_size" not in fdl_c_txt:
            fdl_c.write_text(
                fdl_c_txt
                + "\nvoid\n"
                "fdl_get_sparse_block_size(enum pipe_format format, uint32_t nr_samples,\n"
                "                          uint32_t *blockwidth, uint32_t *blockheight)\n"
                "{\n"
                "   switch (nr_samples) {\n"
                "   case 1:\n"
                "      switch (util_format_get_blocksize(format)) {\n"
                "      case 1:  *blockwidth = 256; *blockheight = 256; break;\n"
                "      case 2:  *blockwidth = 256; *blockheight = 128; break;\n"
                "      case 4:  *blockwidth = 128; *blockheight = 128; break;\n"
                "      case 8:  *blockwidth = 128; *blockheight = 64;  break;\n"
                "      case 16: *blockwidth = 64;  *blockheight = 64;  break;\n"
                "      default: unreachable(\"invalid sparse block size\");\n"
                "      }\n"
                "      break;\n"
                "   case 2:\n"
                "      switch (util_format_get_blocksize(format)) {\n"
                "      case 1:  *blockwidth = 128; *blockheight = 256; break;\n"
                "      case 2:  *blockwidth = 128; *blockheight = 128; break;\n"
                "      case 4:  *blockwidth = 64;  *blockheight = 128; break;\n"
                "      case 8:  *blockwidth = 64;  *blockheight = 64;  break;\n"
                "      case 16: *blockwidth = 32;  *blockheight = 64;  break;\n"
                "      default: unreachable(\"invalid sparse block size\");\n"
                "      }\n"
                "      break;\n"
                "   case 4:\n"
                "      switch (util_format_get_blocksize(format)) {\n"
                "      case 1:  *blockwidth = 128; *blockheight = 128; break;\n"
                "      case 2:  *blockwidth = 128; *blockheight = 64;  break;\n"
                "      case 4:  *blockwidth = 64;  *blockheight = 64;  break;\n"
                "      case 8:  *blockwidth = 64;  *blockheight = 32;  break;\n"
                "      case 16: *blockwidth = 32;  *blockheight = 32;  break;\n"
                "      default: unreachable(\"invalid sparse block size\");\n"
                "      }\n"
                "      break;\n"
                "   case 8:\n"
                "      switch (util_format_get_blocksize(format)) {\n"
                "      case 1:  *blockwidth = 64;  *blockheight = 128; break;\n"
                "      case 2:  *blockwidth = 64;  *blockheight = 64;  break;\n"
                "      case 4:  *blockwidth = 32;  *blockheight = 64;  break;\n"
                "      case 8:  *blockwidth = 32;  *blockheight = 32;  break;\n"
                "      case 16: *blockwidth = 16;  *blockheight = 32;  break;\n"
                "      default: unreachable(\"invalid sparse block size\");\n"
                "      }\n"
                "      break;\n"
                "   default:\n"
                "      unreachable(\"invalid MSAA count\");\n"
                "   }\n"
                "}\n"
            )
            print("  [patched] freedreno_layout.c: add fdl_get_sparse_block_size")

    fd6_layout_c = root / "src/freedreno/fdl/fd6_layout.c"
    if fd6_layout_c.is_file():
        replace_once(
            fd6_layout_c,
            "   if (layout->ubwc || util_format_is_depth_or_stencil(layout->format))\n"
            "      layout->base_align = 4096;\n",
            "   if (layout->ubwc || layout->sparse || util_format_is_depth_or_stencil(layout->format))\n"
            "      layout->base_align = 4096;\n",
            "use 4096 base_align for sparse layouts in fd6_layout.c",
        )
        replace_once(
            fd6_layout_c,
            "   if (layout->ubwc || util_format_is_depth_or_stencil(format))\n"
            "      layout->tile_all = true;\n",
            "   if (layout->ubwc || layout->sparse || util_format_is_depth_or_stencil(format))\n"
            "      layout->tile_all = true;\n\n"
            "   uint32_t sparse_blockwidth = 0, sparse_blockheight = 0;\n"
            "   const uint32_t sparse_blocksize = 65536;\n"
            "   if (layout->sparse) {\n"
            "      fdl_get_sparse_block_size(format, nr_samples,\n"
            "                                &sparse_blockwidth, &sparse_blockheight);\n"
            "      assert(sparse_blocksize == sparse_blockwidth * sparse_blockheight * layout->cpp);\n"
            "   }\n",
            "force tile_all and compute sparse block size in fd6_layout.c",
        )
        replace_once(
            fd6_layout_c,
            "   uint32_t min_3d_layer_size = 0;\n\n"
            "   for (uint32_t level = 0; level < mip_levels; level++) {\n"
            "      uint32_t depth = u_minify(depth0, level);\n"
            "      struct fdl_slice *slice = &layout->slices[level];\n"
            "      struct fdl_slice *ubwc_slice = &layout->ubwc_slices[level];\n"
            "      uint32_t tile_mode = fdl_tile_mode(layout, level);\n"
            "      uint32_t pitch = fdl_pitch(layout, level);\n"
            "      uint32_t height = u_minify(height0, level);\n\n"
            "      uint32_t nblocksy = util_format_get_nblocksy(format, height);\n",
            "   uint32_t min_3d_layer_size = 0;\n"
            "   bool in_sparse_miptail = false;\n\n"
            "   for (uint32_t level = 0; level < mip_levels; level++) {\n"
            "      uint32_t depth = u_minify(depth0, level);\n"
            "      struct fdl_slice *slice = &layout->slices[level];\n"
            "      struct fdl_slice *ubwc_slice = &layout->ubwc_slices[level];\n"
            "      uint32_t tile_mode = fdl_tile_mode(layout, level);\n"
            "      uint32_t pitch = fdl_pitch(layout, level);\n"
            "      uint32_t width = u_minify(width0, level);\n"
            "      uint32_t height = u_minify(height0, level);\n\n"
            "      uint32_t nblocksx = util_format_get_nblocksx(format, width);\n"
            "      uint32_t nblocksy = util_format_get_nblocksy(format, height);\n\n"
            "      if (layout->sparse &&\n"
            "          (nblocksx < sparse_blockwidth || nblocksy < sparse_blockheight) &&\n"
            "          !in_sparse_miptail) {\n"
            "         in_sparse_miptail = true;\n"
            "         layout->mip_tail_first_lod = level;\n"
            "         assert(layout->size % 4096 == 0);\n"
            "      }\n",
            "track mip_tail_first_lod in fd6_layout.c",
        )
        replace_once(
            fd6_layout_c,
            "   if (layout->layer_first) {\n"
            "      layout->layer_size = align64(layout->size, 4096);\n"
            "      layout->size = layout->layer_size * array_size;\n"
            "   }",
            "   if (layout->layer_first) {\n"
            "      layout->layer_size = align64(layout->size, 4096);\n"
            "      if (layout->sparse && !explicit_layout) {\n"
            "         if (!in_sparse_miptail) {\n"
            "            layout->mip_tail_first_lod = layout->mip_levels;\n"
            "            assert(layout->layer_size % 4096 == 0);\n"
            "         }\n"
            "         uint32_t mip_tail_size = fdl_sparse_miptail_size(layout);\n"
            "         if (mip_tail_size == 0)\n"
            "            mip_tail_size = layout->slices[mip_levels - 1].size0;\n"
            "         assert(mip_tail_size % 4096 == 0);\n"
            "         layout->layer_size +=\n"
            "            (sparse_blocksize - (mip_tail_size % sparse_blocksize)) % sparse_blocksize;\n"
            "      }\n"
            "      layout->size = layout->layer_size * array_size;\n"
            "   }",
            "pad sparse layer_size so miptail is a multiple of 64 KiB in fd6_layout.c",
        )
        fd6_txt = fd6_layout_c.read_text()
        if "fdl6_get_ubwc_macrotile_size" not in fd6_txt:
            fd6_layout_c.write_text(
                fd6_txt
                + "\nvoid\n"
                "fdl6_get_ubwc_macrotile_size(const struct fdl_layout *layout,\n"
                "                             uint32_t *macrotile_width,\n"
                "                             uint32_t *macrotile_height)\n"
                "{\n"
                "   uint32_t bw, bh;\n"
                "   switch (layout->cpp) {\n"
                "   case 1:  bw = 32; bh = 8; break;\n"
                "   case 2:\n"
                "      if (is_r8g8(layout)) { bw = 16; bh = 8; }\n"
                "      else { bw = 32; bh = 4; }\n"
                "      break;\n"
                "   case 4:  bw = 16; bh = 4; break;\n"
                "   case 8:  bw = 8;  bh = 4; break;\n"
                "   case 16: bw = 4;  bh = 4; break;\n"
                "   case 32: bw = 4;  bh = 2; break;\n"
                "   case 64: bw = 2;  bh = 2; break;\n"
                "   default: unreachable(\"unknown cpp for macrotile\");\n"
                "   }\n"
                "   *macrotile_width = bw * 4;\n"
                "   *macrotile_height = bh * 4;\n"
                "}\n\n"
                "uint32_t\n"
                "fdl6_get_bank_mask(const struct fdl_layout *layout, unsigned miplevel,\n"
                "                   unsigned highest_bank_bit, unsigned bank_swizzle_levels)\n"
                "{\n"
                "   unsigned offset = (is_r8g8(layout) || layout->cpp == 1) ? 1 : 0;\n"
                "   uint32_t macrotile_width, macrotile_height;\n"
                "   fdl6_get_ubwc_macrotile_size(layout, &macrotile_width, &macrotile_height);\n"
                "   uint32_t macrotile_stride =\n"
                "      fdl_pitch(layout, miplevel) / (macrotile_width * layout->cpp);\n"
                "   uint32_t mask = 0;\n"
                "   if ((bank_swizzle_levels & 0x2) &&\n"
                "       (macrotile_stride & ((1u << (highest_bank_bit - 12 + offset)) - 1)) == 0)\n"
                "      mask |= 0b1;\n"
                "   if ((bank_swizzle_levels & 0x4) &&\n"
                "       (macrotile_stride & ((1u << (highest_bank_bit - 11 + offset)) - 1)) == 0)\n"
                "      mask |= 0b10;\n"
                "   if ((bank_swizzle_levels & 0x1) &&\n"
                "       (macrotile_stride & ((1u << (highest_bank_bit - 10 + offset)) - 1)) == 0)\n"
                "      mask |= 0b100;\n"
                "   return mask;\n"
                "}\n"
            )
            print("  [patched] fd6_layout.c: add fdl6_get_ubwc_macrotile_size and fdl6_get_bank_mask")

    # 24c. Turnip Vulkan 1.3 sparse resources + shaderResourceResidency + shaderResourceMinLod
    tu_dev_h = root / "src/freedreno/vulkan/tu_device.h"
    if tu_dev_h.is_file():
        replace_once(
            tu_dev_h,
            "   bool has_set_iova;\n"
            "   uint64_t va_start;\n"
            "   uint64_t va_size;\n",
            "   bool has_set_iova;\n"
            "   bool has_vm_bind;\n"
            "   unsigned highest_bank_bit;\n"
            "   unsigned ubwc_swizzle;\n"
            "   unsigned macrotile_mode;\n"
            "   uint64_t va_start;\n"
            "   uint64_t va_size;\n",
            "add has_vm_bind and UBWC bank-swizzle params to tu_physical_device",
        )

    tu_knl_h = root / "src/freedreno/vulkan/tu_knl.h"
    if tu_knl_h.is_file():
        replace_once(
            tu_knl_h,
            "struct tu_zombie_vma {",
            "struct tu_sparse_vma {\n"
            "   uint64_t iova;\n"
            "   uint64_t size;\n"
            "   bool map_zero;\n"
            "};\n\n"
            "VkResult tu_sparse_vma_init(struct tu_device *dev, struct tu_sparse_vma *vma,\n"
            "                            uint64_t size, bool map_zero);\n"
            "void tu_sparse_vma_finish(struct tu_device *dev, struct tu_sparse_vma *vma);\n\n"
            "struct tu_zombie_vma {",
            "declare tu_sparse_vma and helpers in tu_knl.h",
        )

    if tu_dev_cc.is_file():
        replace_once(
            tu_dev_cc,
            "   features->sparseBinding = false;\n",
            "   features->sparseBinding = pdevice->has_vm_bind;\n"
            "   features->sparseResidencyBuffer = pdevice->has_vm_bind;\n"
            "   features->sparseResidencyImage2D = pdevice->has_vm_bind;\n"
            "   features->sparseResidency2Samples = pdevice->has_vm_bind;\n"
            "   features->sparseResidency4Samples = pdevice->has_vm_bind;\n"
            "   features->sparseResidencyAliased = pdevice->has_vm_bind;\n"
            "   features->shaderResourceResidency = pdevice->has_vm_bind;\n"
            "   features->shaderResourceMinLod = true;\n",
            "advertise Vulkan sparse residency and shader min_lod features when VM_BIND is present",
        )
        replace_once(
            tu_dev_cc,
            "   props->sparseAddressSpaceSize = 0;\n",
            "   props->sparseAddressSpaceSize = pdevice->has_vm_bind ? pdevice->va_size : 0;\n",
            "report sparseAddressSpaceSize in tu_device.cc",
        )
        replace_once(
            tu_dev_cc,
            "   /* sparse properties */\n"
            "   props->sparseResidencyStandard2DBlockShape = { 0 };\n"
            "   props->sparseResidencyStandard2DMultisampleBlockShape = { 0 };\n"
            "   props->sparseResidencyStandard3DBlockShape = { 0 };\n"
            "   props->sparseResidencyAlignedMipSize = { 0 };\n"
            "   props->sparseResidencyNonResidentStrict = { 0 };\n",
            "   /* sparse properties */\n"
            "   props->sparseResidencyStandard2DBlockShape = pdevice->has_vm_bind;\n"
            "   props->sparseResidencyStandard2DMultisampleBlockShape = pdevice->has_vm_bind;\n"
            "   props->sparseResidencyStandard3DBlockShape = false;\n"
            "   props->sparseResidencyAlignedMipSize = false;\n"
            "   props->sparseResidencyNonResidentStrict = pdevice->has_vm_bind;\n",
            "report Adreno 740 sparse residency properties in tu_device.cc",
        )
        replace_once(
            tu_dev_cc,
            "      p->queueFamilyProperties = tu_queue_family_properties;\n",
            "      p->queueFamilyProperties = tu_queue_family_properties;\n"
            "      if (pdevice->has_vm_bind)\n"
            "         p->queueFamilyProperties.queueFlags |= VK_QUEUE_SPARSE_BINDING_BIT;\n",
            "expose VK_QUEUE_SPARSE_BINDING_BIT on graphics/compute queue",
        )

    if tu_sh_cc.is_file():
        replace_once(
            tu_sh_cc,
            "   case nir_intrinsic_image_deref_load:\n"
            "   case nir_intrinsic_image_deref_store:\n",
            "   case nir_intrinsic_image_deref_load:\n"
            "   case nir_intrinsic_image_deref_sparse_load:\n"
            "   case nir_intrinsic_image_deref_store:\n",
            "lower image_deref_sparse_load to bindless in tu_shader.cc",
        )

    tu_cmd_cc = root / "src/freedreno/vulkan/tu_cmd_buffer.cc"
    if tu_cmd_cc.is_file():
        replace_once(
            tu_cmd_cc,
            "      uint32_t size = buf->bo->size - (iova - buf->bo->iova);\n",
            "      uint32_t size = buf->bo ? (buf->bo->size - (iova - buf->bo->iova))\n"
            "                              : (uint32_t)(buf->vk.size - pOffsets[i]);\n",
            "avoid NULL buf->bo deref on sparse transform-feedback buffers",
        )

    tu_buf_h = root / "src/freedreno/vulkan/tu_buffer.h"
    if tu_buf_h.is_file():
        replace_once(
            tu_buf_h,
            "#include \"vk_buffer.h\"\n",
            "#include \"vk_buffer.h\"\n"
            "#include \"tu_knl.h\"\n",
            "include tu_knl.h in tu_buffer.h",
        )
        replace_once(
            tu_buf_h,
            "   struct tu_bo *bo;\n"
            "   uint64_t iova;\n"
            "   uint64_t bo_size;\n",
            "   struct tu_bo *bo;\n"
            "   struct tu_sparse_vma vma;\n"
            "   uint64_t iova;\n"
            "   uint64_t bo_size;\n",
            "add tu_sparse_vma to struct tu_buffer",
        )

    tu_buf_cc = root / "src/freedreno/vulkan/tu_buffer.cc"
    if tu_buf_cc.is_file():
        replace_once(
            tu_buf_cc,
            "   TU_RMV(buffer_create, device, buffer);\n",
            "   if (buffer->vk.create_flags & VK_BUFFER_CREATE_SPARSE_BINDING_BIT) {\n"
            "      uint64_t vma_size = align64(MAX2(pCreateInfo->size, 1ULL), 65536ULL);\n"
            "      VkResult result = tu_sparse_vma_init(\n"
            "         device, &buffer->vma, vma_size,\n"
            "         !!(buffer->vk.create_flags & VK_BUFFER_CREATE_SPARSE_RESIDENCY_BIT));\n"
            "      if (result != VK_SUCCESS) {\n"
            "         vk_buffer_destroy(&device->vk, pAllocator, &buffer->vk);\n"
            "         return result;\n"
            "      }\n"
            "      buffer->iova = buffer->vma.iova;\n"
            "      buffer->bo_size = buffer->vma.size;\n"
            "   }\n\n"
            "   TU_RMV(buffer_create, device, buffer);\n",
            "reserve sparse VMA on sparse VkBuffer creation",
        )
        replace_once(
            tu_buf_cc,
            "   if (buffer->iova)\n"
            "      vk_address_binding_report(&instance->vk, &buffer->vk.base,\n"
            "                                buffer->iova, buffer->bo_size,\n"
            "                                VK_DEVICE_ADDRESS_BINDING_TYPE_UNBIND_EXT);\n\n\n"
            "   vk_buffer_destroy(&device->vk, pAllocator, &buffer->vk);\n",
            "   if (buffer->iova)\n"
            "      vk_address_binding_report(&instance->vk, &buffer->vk.base,\n"
            "                                buffer->iova, buffer->bo_size,\n"
            "                                VK_DEVICE_ADDRESS_BINDING_TYPE_UNBIND_EXT);\n\n"
            "   if (buffer->vk.create_flags & VK_BUFFER_CREATE_SPARSE_BINDING_BIT)\n"
            "      tu_sparse_vma_finish(device, &buffer->vma);\n\n"
            "   vk_buffer_destroy(&device->vk, pAllocator, &buffer->vk);\n",
            "release sparse VMA on sparse VkBuffer destruction",
        )
        replace_once(
            tu_buf_cc,
            "   uint64_t size = pInfo->pCreateInfo->size;\n"
            "   pMemoryRequirements->memoryRequirements = (VkMemoryRequirements) {\n"
            "      .size = MAX2(align64(size, 64), size),\n"
            "      .alignment = 64,\n"
            "      .memoryTypeBits = (1 << device->physical_device->memory.type_count) - 1,\n"
            "   };",
            "   uint64_t size = pInfo->pCreateInfo->size;\n"
            "   bool sparse = !!(pInfo->pCreateInfo->flags & VK_BUFFER_CREATE_SPARSE_BINDING_BIT);\n"
            "   uint64_t align = sparse ? 65536ULL : 64ULL;\n"
            "   pMemoryRequirements->memoryRequirements = (VkMemoryRequirements) {\n"
            "      .size = MAX2(align64(size, align), size),\n"
            "      .alignment = align,\n"
            "      .memoryTypeBits = (1 << device->physical_device->memory.type_count) - 1,\n"
            "   };",
            "report 64 KiB size/alignment for sparse VkBuffers",
        )

    tu_img_h = root / "src/freedreno/vulkan/tu_image.h"
    if tu_img_h.is_file():
        replace_once(
            tu_img_h,
            "#include \"tu_common.h\"\n",
            "#include \"tu_common.h\"\n"
            "#include \"tu_knl.h\"\n",
            "include tu_knl.h in tu_image.h",
        )
        replace_once(
            tu_img_h,
            "   /* Set when bound */\n"
            "   struct tu_bo *bo;\n"
            "   uint64_t iova;\n",
            "   /* Set when bound */\n"
            "   struct tu_bo *bo;\n"
            "   struct tu_sparse_vma vma;\n"
            "   uint64_t iova;\n",
            "add tu_sparse_vma to struct tu_image",
        )
        replace_once(
            tu_img_h,
            "tiling_possible(VkFormat format);\n",
            "tiling_possible(VkFormat format);\n\n"
            "VkSparseImageFormatProperties\n"
            "tu_fill_sparse_image_fmt_props(VkImageAspectFlags aspects,\n"
            "                               enum pipe_format format,\n"
            "                               VkSampleCountFlagBits samples);\n\n"
            "typedef void (*tu_sparse_bind_cb)(void *ctx, uint64_t image_offset,\n"
            "                                  struct tu_bo *bo, uint64_t bo_offset,\n"
            "                                  uint64_t range);\n\n"
            "void\n"
            "tu_bind_sparse_image(struct tu_device *device,\n"
            "                     struct tu_image *image,\n"
            "                     const VkSparseImageMemoryBind *bind,\n"
            "                     tu_sparse_bind_cb emit_cb, void *cb_ctx);\n",
            "declare sparse image format & binding helpers in tu_image.h",
        )

    tu_fmt_cc = root / "src/freedreno/vulkan/tu_formats.cc"
    if tu_fmt_cc.is_file():
        replace_once(
            tu_fmt_cc,
            "   if (format_feature_flags == 0)\n"
            "      return tu_image_unsupported_format(pImageFormatProperties);\n",
            "   if (format_feature_flags == 0)\n"
            "      return tu_image_unsupported_format(pImageFormatProperties);\n\n"
            "   if (info->flags & VK_IMAGE_CREATE_SPARSE_BINDING_BIT) {\n"
            "      if (!physical_device->has_vm_bind)\n"
            "         return tu_image_unsupported_format(pImageFormatProperties);\n"
            "   }\n\n"
            "   if (info->flags & VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT) {\n"
            "      if (!physical_device->has_vm_bind)\n"
            "         return tu_image_unsupported_format(pImageFormatProperties);\n"
            "      if (vk_format_get_plane_count(info->format) > 1)\n"
            "         return tu_image_unsupported_format(pImageFormatProperties);\n"
            "      if (info->type != VK_IMAGE_TYPE_2D ||\n"
            "          info->tiling != VK_IMAGE_TILING_OPTIMAL ||\n"
            "          !tiling_possible(info->format) ||\n"
            "          (info->usage & VK_IMAGE_USAGE_FRAGMENT_DENSITY_MAP_BIT_EXT))\n"
            "         return tu_image_unsupported_format(pImageFormatProperties);\n"
            "      enum pipe_format sp_pfmt = vk_format_to_pipe_format(info->format);\n"
            "      unsigned sp_bs = util_format_get_blocksize(sp_pfmt);\n"
            "      if (info->format != VK_FORMAT_D32_SFLOAT_S8_UINT &&\n"
            "          (!util_is_power_of_two_nonzero(sp_bs) || sp_bs > 16))\n"
            "         return tu_image_unsupported_format(pImageFormatProperties);\n"
            "   }\n",
            "validate sparse image format eligibility in tu_get_image_format_properties",
        )
        replace_once(
            tu_fmt_cc,
            "VKAPI_ATTR void VKAPI_CALL\n"
            "tu_GetPhysicalDeviceSparseImageFormatProperties2(\n"
            "   VkPhysicalDevice physicalDevice,\n"
            "   const VkPhysicalDeviceSparseImageFormatInfo2 *pFormatInfo,\n"
            "   uint32_t *pPropertyCount,\n"
            "   VkSparseImageFormatProperties2 *pProperties)\n"
            "{\n"
            "   /* Sparse images are not yet supported. */\n"
            "   *pPropertyCount = 0;\n"
            "}",
            "VKAPI_ATTR void VKAPI_CALL\n"
            "tu_GetPhysicalDeviceSparseImageFormatProperties2(\n"
            "   VkPhysicalDevice physicalDevice,\n"
            "   const VkPhysicalDeviceSparseImageFormatInfo2 *pFormatInfo,\n"
            "   uint32_t *pPropertyCount,\n"
            "   VkSparseImageFormatProperties2 *pProperties)\n"
            "{\n"
            "   const VkPhysicalDeviceImageFormatInfo2 img_fmt_info = {\n"
            "      .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,\n"
            "      .format = pFormatInfo->format,\n"
            "      .type = pFormatInfo->type,\n"
            "      .tiling = pFormatInfo->tiling,\n"
            "      .usage = pFormatInfo->usage,\n"
            "      .flags = VK_IMAGE_CREATE_SPARSE_BINDING_BIT |\n"
            "               VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT,\n"
            "   };\n"
            "   VkImageFormatProperties2 img_fmt_props2 = {\n"
            "      .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,\n"
            "      .pNext = NULL,\n"
            "   };\n\n"
            "   if (tu_GetPhysicalDeviceImageFormatProperties2(physicalDevice,\n"
            "                                                  &img_fmt_info,\n"
            "                                                  &img_fmt_props2) != VK_SUCCESS) {\n"
            "      *pPropertyCount = 0;\n"
            "      return;\n"
            "   }\n\n"
            "   if (!(pFormatInfo->samples & img_fmt_props2.imageFormatProperties.sampleCounts)) {\n"
            "      *pPropertyCount = 0;\n"
            "      return;\n"
            "   }\n\n"
            "   VK_OUTARRAY_MAKE_TYPED(VkSparseImageFormatProperties2, out,\n"
            "                          pProperties, pPropertyCount);\n\n"
            "   VkImageAspectFlags aspects = vk_format_aspects(pFormatInfo->format);\n"
            "   const enum pipe_format pipe_format = vk_format_to_pipe_format(pFormatInfo->format);\n\n"
            "   if (pFormatInfo->format == VK_FORMAT_D32_SFLOAT_S8_UINT) {\n"
            "      u_foreach_bit (b, aspects) {\n"
            "         VkImageAspectFlags aspect = BIT(b);\n"
            "         enum pipe_format aspect_format =\n"
            "            tu6_plane_format(pFormatInfo->format,\n"
            "                             tu6_plane_index(pFormatInfo->format, aspect));\n"
            "         vk_outarray_append_typed(VkSparseImageFormatProperties2, &out, props) {\n"
            "            props->properties = tu_fill_sparse_image_fmt_props(\n"
            "               aspect, aspect_format, pFormatInfo->samples);\n"
            "         }\n"
            "      }\n"
            "   } else {\n"
            "      vk_outarray_append_typed(VkSparseImageFormatProperties2, &out, props) {\n"
            "         props->properties = tu_fill_sparse_image_fmt_props(\n"
            "            aspects, pipe_format, pFormatInfo->samples);\n"
            "      }\n"
            "   }\n"
            "}",
            "implement tu_GetPhysicalDeviceSparseImageFormatProperties2",
        )

    tu_img_cc = root / "src/freedreno/vulkan/tu_image.cc"
    if tu_img_cc.is_file():
        replace_once(
            tu_img_cc,
            "   if (has_r8g8 && tile_mode == TILE6_3 && !image->ubwc_enabled) {\n"
            "      tile_mode = TILE6_LINEAR;\n"
            "   }\n",
            "   if (has_r8g8 && tile_mode == TILE6_3 && !image->ubwc_enabled &&\n"
            "       !(image->vk.create_flags & VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT)) {\n"
            "      tile_mode = TILE6_LINEAR;\n"
            "   }\n",
            "keep TILE6_3 for sparse R8G8 images on Adreno 740",
        )
        replace_once(
            tu_img_cc,
            "      layout->tile_mode = tile_mode;\n"
            "      layout->ubwc = image->ubwc_enabled;\n",
            "      layout->tile_mode = tile_mode;\n"
            "      layout->ubwc = image->ubwc_enabled;\n"
            "      layout->sparse = !!(image->vk.create_flags & VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT);\n",
            "set layout->sparse before fdl6_layout",
        )
        replace_once(
            tu_img_cc,
            "   if (util_format_has_depth(desc) && device->use_lrz) {\n",
            "   if (util_format_has_depth(desc) && device->use_lrz &&\n"
            "       !(image->vk.create_flags & VK_IMAGE_CREATE_SPARSE_BINDING_BIT)) {\n",
            "disable LRZ on sparse depth images",
        )
        replace_once(
            tu_img_cc,
            "   if (image->force_linear_tile ||\n"
            "       !ubwc_possible(device, image->vk.format, pCreateInfo->imageType,\n"
            "                      pCreateInfo->usage, image->vk.stencil_usage,\n"
            "                      device->physical_device->info, pCreateInfo->samples,\n"
            "                      device->use_z24uint_s8uint))\n"
            "      image->ubwc_enabled = false;\n",
            "   if (image->force_linear_tile ||\n"
            "       (pCreateInfo->flags & VK_IMAGE_CREATE_SPARSE_BINDING_BIT) ||\n"
            "       !ubwc_possible(device, image->vk.format, pCreateInfo->imageType,\n"
            "                      pCreateInfo->usage, image->vk.stencil_usage,\n"
            "                      device->physical_device->info, pCreateInfo->samples,\n"
            "                      device->use_z24uint_s8uint))\n"
            "      image->ubwc_enabled = false;\n",
            "disable UBWC on sparse images",
        )
        replace_once(
            tu_img_cc,
            "         if ((r8g8_r16 && !mutable_ubwc_fc) || fmt_list_has_swaps) {\n"
            "            image->ubwc_enabled = false;\n"
            "            image->force_linear_tile = true;\n"
            "         }\n",
            "         if ((r8g8_r16 && !mutable_ubwc_fc) || fmt_list_has_swaps) {\n"
            "            image->ubwc_enabled = false;\n"
            "            if (!(pCreateInfo->flags & VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT))\n"
            "               image->force_linear_tile = true;\n"
            "         }\n",
            "never force linear tiling on mutable sparse residency images",
        )
        replace_once(
            tu_img_cc,
            "   result = TU_CALLX(device, tu_image_update_layout)(device, image, modifier,\n"
            "                                                    plane_layouts);\n"
            "   if (result != VK_SUCCESS)\n"
            "      goto fail;\n",
            "   result = TU_CALLX(device, tu_image_update_layout)(device, image, modifier,\n"
            "                                                    plane_layouts);\n"
            "   if (result != VK_SUCCESS)\n"
            "      goto fail;\n\n"
            "   if (image->vk.create_flags & VK_IMAGE_CREATE_SPARSE_BINDING_BIT) {\n"
            "      uint64_t vma_size = align64(MAX2(image->total_size, 1ULL), 65536ULL);\n"
            "      result = tu_sparse_vma_init(\n"
            "         device, &image->vma, vma_size,\n"
            "         !!(image->vk.create_flags & VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT));\n"
            "      if (result != VK_SUCCESS)\n"
            "         goto fail;\n"
            "      image->iova = image->vma.iova;\n"
            "   }\n",
            "reserve sparse VMA on sparse VkImage creation",
        )
        replace_once(
            tu_img_cc,
            "   if (image->iova)\n"
            "      vk_address_binding_report(&instance->vk, &image->vk.base,\n"
            "                                image->iova, image->total_size,\n"
            "                                VK_DEVICE_ADDRESS_BINDING_TYPE_UNBIND_EXT);\n\n"
            "   vk_image_destroy(&device->vk, pAllocator, &image->vk);\n",
            "   if (image->iova)\n"
            "      vk_address_binding_report(&instance->vk, &image->vk.base,\n"
            "                                image->iova, image->total_size,\n"
            "                                VK_DEVICE_ADDRESS_BINDING_TYPE_UNBIND_EXT);\n\n"
            "   if (image->vk.create_flags & VK_IMAGE_CREATE_SPARSE_BINDING_BIT)\n"
            "      tu_sparse_vma_finish(device, &image->vma);\n\n"
            "   vk_image_destroy(&device->vk, pAllocator, &image->vk);\n",
            "release sparse VMA on sparse VkImage destruction",
        )
        replace_once(
            tu_img_cc,
            "   pMemoryRequirements->memoryRequirements = (VkMemoryRequirements) {\n"
            "      .size = image->total_size,\n"
            "      .alignment = image->layout[0].base_align,\n"
            "      .memoryTypeBits = (1 << dev->physical_device->memory.type_count) - 1,\n"
            "   };",
            "   bool sparse = !!(image->vk.create_flags & VK_IMAGE_CREATE_SPARSE_BINDING_BIT);\n"
            "   pMemoryRequirements->memoryRequirements = (VkMemoryRequirements) {\n"
            "      .size = sparse ? align64(image->total_size, 65536ULL) : image->total_size,\n"
            "      .alignment = sparse ? 65536ULL : image->layout[0].base_align,\n"
            "      .memoryTypeBits = (1 << dev->physical_device->memory.type_count) - 1,\n"
            "   };",
            "report 64 KiB alignment/size for sparse VkImages",
        )
        replace_once(
            tu_img_cc,
            "VKAPI_ATTR void VKAPI_CALL\n"
            "tu_GetImageSparseMemoryRequirements2(\n"
            "   VkDevice device,\n"
            "   const VkImageSparseMemoryRequirementsInfo2 *pInfo,\n"
            "   uint32_t *pSparseMemoryRequirementCount,\n"
            "   VkSparseImageMemoryRequirements2 *pSparseMemoryRequirements)\n"
            "{\n"
            "   tu_stub();\n"
            "}",
            "VkSparseImageFormatProperties\n"
            "tu_fill_sparse_image_fmt_props(VkImageAspectFlags aspects,\n"
            "                               enum pipe_format format,\n"
            "                               VkSampleCountFlagBits samples)\n"
            "{\n"
            "   uint32_t width, height;\n"
            "   fdl_get_sparse_block_size(format, samples, &width, &height);\n"
            "   VkSparseImageFormatProperties props = {\n"
            "      .aspectMask = aspects,\n"
            "      .imageGranularity = {\n"
            "         .width = width * util_format_get_blockwidth(format),\n"
            "         .height = height * util_format_get_blockheight(format),\n"
            "         .depth = 1,\n"
            "      },\n"
            "      .flags = 0,\n"
            "   };\n"
            "   return props;\n"
            "}\n\n"
            "static VkSparseImageMemoryRequirements\n"
            "tu_fill_sparse_image_memory_reqs(const struct fdl_layout *layout,\n"
            "                                 VkImageAspectFlags aspects)\n"
            "{\n"
            "   VkSparseImageMemoryRequirements reqs = {\n"
            "      .formatProperties = tu_fill_sparse_image_fmt_props(\n"
            "         aspects, layout->format, (VkSampleCountFlagBits)layout->nr_samples),\n"
            "      .imageMipTailFirstLod = layout->mip_tail_first_lod,\n"
            "      .imageMipTailSize = fdl_sparse_miptail_size(layout),\n"
            "      .imageMipTailOffset = fdl_sparse_miptail_offset(layout),\n"
            "      .imageMipTailStride = layout->layer_size,\n"
            "   };\n"
            "   return reqs;\n"
            "}\n\n"
            "static void\n"
            "tu_get_image_sparse_memory_requirements(\n"
            "   struct tu_device *dev,\n"
            "   struct tu_image *image,\n"
            "   uint32_t *pSparseMemoryRequirementCount,\n"
            "   VkSparseImageMemoryRequirements2 *pMemoryRequirements)\n"
            "{\n"
            "   VK_OUTARRAY_MAKE_TYPED(VkSparseImageMemoryRequirements2, out,\n"
            "                          pMemoryRequirements, pSparseMemoryRequirementCount);\n"
            "   if (!(image->vk.create_flags & VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT))\n"
            "      return;\n"
            "   if (image->vk.format == VK_FORMAT_D32_SFLOAT_S8_UINT) {\n"
            "      u_foreach_bit (b, image->vk.aspects) {\n"
            "         VkImageAspectFlags aspect = BIT(b);\n"
            "         const struct fdl_layout *layout =\n"
            "            &image->layout[tu6_plane_index(image->vk.format, aspect)];\n"
            "         vk_outarray_append_typed(VkSparseImageMemoryRequirements2, &out, reqs) {\n"
            "            reqs->memoryRequirements =\n"
            "               tu_fill_sparse_image_memory_reqs(layout, aspect);\n"
            "         }\n"
            "      }\n"
            "   } else {\n"
            "      vk_outarray_append_typed(VkSparseImageMemoryRequirements2, &out, reqs) {\n"
            "         reqs->memoryRequirements =\n"
            "            tu_fill_sparse_image_memory_reqs(&image->layout[0], image->vk.aspects);\n"
            "      }\n"
            "   }\n"
            "}\n\n"
            "void\n"
            "tu_bind_sparse_image(struct tu_device *device,\n"
            "                     struct tu_image *image,\n"
            "                     const VkSparseImageMemoryBind *bind,\n"
            "                     tu_sparse_bind_cb emit_cb, void *cb_ctx)\n"
            "{\n"
            "   VK_FROM_HANDLE(tu_device_memory, mem, bind->memory);\n"
            "   const struct fdl_layout *layout =\n"
            "      &image->layout[tu6_plane_index(image->vk.format,\n"
            "                                     bind->subresource.aspectMask)];\n"
            "   struct tu_bo *bo = mem ? mem->bo : NULL;\n"
            "   uint64_t bo_offset = mem ? bind->memoryOffset : 0;\n"
            "   uint32_t sparse_width, sparse_height;\n"
            "   uint32_t macrotile_width, macrotile_height;\n"
            "   fdl_get_sparse_block_size(layout->format, layout->nr_samples,\n"
            "                             &sparse_width, &sparse_height);\n"
            "   fdl6_get_ubwc_macrotile_size(layout, &macrotile_width, &macrotile_height);\n"
            "   assert(sparse_width % macrotile_width == 0);\n"
            "   assert(sparse_height % macrotile_height == 0);\n\n"
            "   uint32_t blockwidth = util_format_get_blockwidth(layout->format);\n"
            "   uint32_t blockheight = util_format_get_blockheight(layout->format);\n"
            "   uint32_t x_start = bind->offset.x / blockwidth;\n"
            "   uint32_t x_end = DIV_ROUND_UP(bind->offset.x + bind->extent.width, blockwidth);\n"
            "   uint32_t y_start = bind->offset.y / blockheight;\n"
            "   uint32_t y_end = DIV_ROUND_UP(bind->offset.y + bind->extent.height, blockheight);\n"
            "   uint32_t cpp = layout->cpp;\n"
            "   uint32_t pitch = fdl_pitch(layout, bind->subresource.mipLevel);\n"
            "   uint64_t image_offset = fdl_surface_offset(layout,\n"
            "                                              bind->subresource.mipLevel,\n"
            "                                              bind->subresource.arrayLayer);\n"
            "   unsigned hbb = device->physical_device->highest_bank_bit;\n"
            "   unsigned swizzle = device->physical_device->ubwc_swizzle;\n"
            "   uint32_t bank_mask = fdl6_get_bank_mask(layout, bind->subresource.mipLevel,\n"
            "                                           hbb, swizzle);\n"
            "   uint32_t bank_shift = hbb - 1;\n"
            "   bank_mask *= macrotile_height;\n"
            "   bank_shift -= util_logbase2(macrotile_height);\n\n"
            "   uint64_t prev_image_offset = 0;\n"
            "   uint64_t prev_bo_offset = 0;\n"
            "   uint64_t bind_range = 0;\n\n"
            "   for (unsigned sy = y_start; sy < y_end; sy += sparse_height) {\n"
            "      for (unsigned sx = x_start; sx < x_end; sx += sparse_width,\n"
            "           bo_offset += 65536) {\n"
            "         uint64_t row_bo_offset = bo_offset;\n"
            "         for (unsigned ty = sy; ty < MIN2(sy + sparse_height, y_end);\n"
            "              ty += macrotile_height,\n"
            "              row_bo_offset += (uint64_t)sparse_width * macrotile_height * cpp) {\n"
            "            uint64_t row_image_offset = image_offset + (uint64_t)pitch * ty;\n"
            "            uint32_t x_swizzle = (ty & bank_mask) << bank_shift;\n"
            "            uint64_t column_bo_offset = row_bo_offset;\n"
            "            for (unsigned tx = sx; tx < MIN2(sx + sparse_width, x_end);\n"
            "                 tx += macrotile_width, column_bo_offset += 4096) {\n"
            "               uint64_t tile_off =\n"
            "                  (((uint64_t)tx * macrotile_height * cpp) ^ x_swizzle) + row_image_offset;\n"
            "               if (!bind_range) {\n"
            "                  prev_image_offset = tile_off;\n"
            "                  prev_bo_offset = bo ? column_bo_offset : 0;\n"
            "                  bind_range = 4096;\n"
            "               } else if (prev_image_offset + bind_range == tile_off &&\n"
            "                          (!bo || prev_bo_offset + bind_range == column_bo_offset)) {\n"
            "                  bind_range += 4096;\n"
            "               } else {\n"
            "                  emit_cb(cb_ctx, prev_image_offset, bo, prev_bo_offset, bind_range);\n"
            "                  prev_image_offset = tile_off;\n"
            "                  prev_bo_offset = bo ? column_bo_offset : 0;\n"
            "                  bind_range = 4096;\n"
            "               }\n"
            "            }\n"
            "         }\n"
            "      }\n"
            "   }\n"
            "   if (bind_range)\n"
            "      emit_cb(cb_ctx, prev_image_offset, bo, prev_bo_offset, bind_range);\n"
            "}\n\n"
            "VKAPI_ATTR void VKAPI_CALL\n"
            "tu_GetImageSparseMemoryRequirements2(\n"
            "   VkDevice _device,\n"
            "   const VkImageSparseMemoryRequirementsInfo2 *pInfo,\n"
            "   uint32_t *pSparseMemoryRequirementCount,\n"
            "   VkSparseImageMemoryRequirements2 *pSparseMemoryRequirements)\n"
            "{\n"
            "   VK_FROM_HANDLE(tu_device, device, _device);\n"
            "   VK_FROM_HANDLE(tu_image, image, pInfo->image);\n"
            "   tu_get_image_sparse_memory_requirements(device, image,\n"
            "                                           pSparseMemoryRequirementCount,\n"
            "                                           pSparseMemoryRequirements);\n"
            "}",
            "implement sparse image memory reqs and bank-swizzled tu_bind_sparse_image",
        )
        replace_once(
            tu_img_cc,
            "VKAPI_ATTR void VKAPI_CALL\n"
            "tu_GetDeviceImageSparseMemoryRequirements(\n"
            "    VkDevice device,\n"
            "    const VkDeviceImageMemoryRequirements *pInfo,\n"
            "    uint32_t *pSparseMemoryRequirementCount,\n"
            "    VkSparseImageMemoryRequirements2 *pSparseMemoryRequirements)\n"
            "{\n"
            "   tu_stub();\n"
            "}",
            "VKAPI_ATTR void VKAPI_CALL\n"
            "tu_GetDeviceImageSparseMemoryRequirements(\n"
            "    VkDevice _device,\n"
            "    const VkDeviceImageMemoryRequirements *pInfo,\n"
            "    uint32_t *pSparseMemoryRequirementCount,\n"
            "    VkSparseImageMemoryRequirements2 *pSparseMemoryRequirements)\n"
            "{\n"
            "   VK_FROM_HANDLE(tu_device, device, _device);\n"
            "   struct tu_image image = {0};\n"
            "   vk_image_init(&device->vk, &image.vk, pInfo->pCreateInfo);\n"
            "   tu_image_init(device, &image, pInfo->pCreateInfo);\n"
            "   TU_CALLX(device, tu_image_update_layout)(device, &image, DRM_FORMAT_MOD_INVALID, NULL);\n"
            "   tu_get_image_sparse_memory_requirements(device, &image,\n"
            "                                           pSparseMemoryRequirementCount,\n"
            "                                           pSparseMemoryRequirements);\n"
            "}",
            "implement tu_GetDeviceImageSparseMemoryRequirements",
        )

    if tu_msm_cc.is_file():
        replace_once(
            tu_msm_cc,
            "#include \"tu_cmd_buffer.h\"\n",
            "#include \"util/u_dynarray.h\"\n"
            "#include \"tu_buffer.h\"\n"
            "#include \"tu_cmd_buffer.h\"\n"
            "#include \"tu_image.h\"\n",
            "include u_dynarray, tu_buffer, tu_image in tu_knl_drm_msm.cc",
        )
        replace_once(
            tu_msm_cc,
            "static VkResult\n"
            "msm_queue_submit(struct tu_queue *queue, struct vk_queue_submit *submit)\n"
            "{\n",
            "VkResult\n"
            "tu_sparse_vma_init(struct tu_device *dev, struct tu_sparse_vma *vma,\n"
            "                   uint64_t size, bool map_zero)\n"
            "{\n"
            "   uint64_t align_sz = MAX2(65536ULL, (uint64_t)os_page_size);\n"
            "   uint64_t alloc_sz = align64(MAX2(size, align_sz), align_sz);\n\n"
            "   msm_vma_lock(dev);\n"
            "   tu_free_zombie_vma_locked(dev, false);\n"
            "   dev->vma.alloc_high = false;\n"
            "   uint64_t iova = util_vma_heap_alloc(&dev->vma, alloc_sz, align_sz);\n"
            "   if (!iova) {\n"
            "      tu_free_zombie_vma_locked(dev, true);\n"
            "      iova = util_vma_heap_alloc(&dev->vma, alloc_sz, align_sz);\n"
            "   }\n"
            "   if (!iova) {\n"
            "      msm_vma_unlock(dev);\n"
            "      return vk_error(dev, VK_ERROR_OUT_OF_DEVICE_MEMORY);\n"
            "   }\n\n"
            "   struct drm_msm_vm_bind_op op = {\n"
            "      .op = MSM_VM_BIND_OP_RESERVE,\n"
            "      .handle = 0,\n"
            "      .obj_offset = 0,\n"
            "      .iova = iova,\n"
            "      .range = alloc_sz,\n"
            "      .flags = map_zero ? MSM_VM_BIND_FLAG_MAP_NULL : 0u,\n"
            "      .pad = 0,\n"
            "   };\n"
            "   struct drm_msm_vm_bind req = {\n"
            "      .flags = 0,\n"
            "      .nr_ops = 1,\n"
            "      .ops = (uint64_t)(uintptr_t)&op,\n"
            "      .nr_in_syncobjs = 0,\n"
            "      .nr_out_syncobjs = 0,\n"
            "      .in_syncobjs = 0,\n"
            "      .out_syncobjs = 0,\n"
            "      .syncobj_stride = sizeof(struct drm_msm_gem_submit_syncobj),\n"
            "      .pad = 0,\n"
            "   };\n"
            "   int ret = drmIoctl(dev->fd, DRM_IOCTL_MSM_VM_BIND, &req);\n"
            "   if (ret != 0) {\n"
            "      util_vma_heap_free(&dev->vma, iova, alloc_sz);\n"
            "      msm_vma_unlock(dev);\n"
            "      mesa_loge(\"MSM_VM_BIND(RESERVE) failed: %d\", errno);\n"
            "      return vk_error(dev, VK_ERROR_OUT_OF_DEVICE_MEMORY);\n"
            "   }\n\n"
            "   vma->iova = iova;\n"
            "   vma->size = alloc_sz;\n"
            "   vma->map_zero = map_zero;\n"
            "   msm_vma_unlock(dev);\n"
            "   return VK_SUCCESS;\n"
            "}\n\n"
            "void\n"
            "tu_sparse_vma_finish(struct tu_device *dev, struct tu_sparse_vma *vma)\n"
            "{\n"
            "   if (!vma || !vma->iova || !vma->size)\n"
            "      return;\n\n"
            "   msm_vma_lock(dev);\n"
            "   struct drm_msm_vm_bind_op op = {\n"
            "      .op = MSM_VM_BIND_OP_RELEASE,\n"
            "      .handle = 0,\n"
            "      .obj_offset = 0,\n"
            "      .iova = vma->iova,\n"
            "      .range = vma->size,\n"
            "      .flags = 0,\n"
            "      .pad = 0,\n"
            "   };\n"
            "   struct drm_msm_vm_bind req = {\n"
            "      .flags = 0,\n"
            "      .nr_ops = 1,\n"
            "      .ops = (uint64_t)(uintptr_t)&op,\n"
            "      .nr_in_syncobjs = 0,\n"
            "      .nr_out_syncobjs = 0,\n"
            "      .in_syncobjs = 0,\n"
            "      .out_syncobjs = 0,\n"
            "      .syncobj_stride = sizeof(struct drm_msm_gem_submit_syncobj),\n"
            "      .pad = 0,\n"
            "   };\n"
            "   (void)drmIoctl(dev->fd, DRM_IOCTL_MSM_VM_BIND, &req);\n"
            "   util_vma_heap_free(&dev->vma, vma->iova, vma->size);\n"
            "   vma->iova = 0;\n"
            "   vma->size = 0;\n"
            "   msm_vma_unlock(dev);\n"
            "}\n\n"
            "struct tu_msm_sparse_emit_ctx {\n"
            "   struct util_dynarray *ops;\n"
            "   const struct tu_sparse_vma *vma;\n"
            "};\n\n"
            "static void\n"
            "msm_sparse_emit_op(void *_ctx, uint64_t res_offset,\n"
            "                   struct tu_bo *bo, uint64_t bo_offset, uint64_t range)\n"
            "{\n"
            "   struct tu_msm_sparse_emit_ctx *ctx = (struct tu_msm_sparse_emit_ctx *)_ctx;\n"
            "   if (range == 0)\n"
            "      return;\n"
            "   struct drm_msm_vm_bind_op op = {\n"
            "      .op = bo ? MSM_VM_BIND_OP_MAP\n"
            "               : (ctx->vma->map_zero ? MSM_VM_BIND_OP_MAP_NULL : MSM_VM_BIND_OP_UNMAP),\n"
            "      .handle = bo ? bo->gem_handle : 0u,\n"
            "      .obj_offset = bo ? bo_offset : 0ULL,\n"
            "      .iova = ctx->vma->iova + res_offset,\n"
            "      .range = range,\n"
            "      .flags = 0,\n"
            "      .pad = 0,\n"
            "   };\n"
            "   util_dynarray_append(ctx->ops, struct drm_msm_vm_bind_op, op);\n"
            "}\n\n"
            "static VkResult\n"
            "msm_queue_submit_sparse(struct tu_queue *queue, struct vk_queue_submit *submit)\n"
            "{\n"
            "   struct tu_device *dev = queue->device;\n"
            "   struct util_dynarray ops;\n"
            "   util_dynarray_init(&ops, NULL);\n\n"
            "   for (uint32_t i = 0; i < submit->buffer_bind_count; i++) {\n"
            "      const VkSparseBufferMemoryBindInfo *info = &submit->buffer_binds[i];\n"
            "      VK_FROM_HANDLE(tu_buffer, buf, info->buffer);\n"
            "      struct tu_msm_sparse_emit_ctx ectx = { &ops, &buf->vma };\n"
            "      for (uint32_t j = 0; j < info->bindCount; j++) {\n"
            "         const VkSparseMemoryBind *b = &info->pBinds[j];\n"
            "         VK_FROM_HANDLE(tu_device_memory, mem, b->memory);\n"
            "         uint64_t sz = align64(b->size, 4096ULL);\n"
            "         if (b->resourceOffset + sz > buf->vma.size)\n"
            "            sz = buf->vma.size - b->resourceOffset;\n"
            "         msm_sparse_emit_op(&ectx, b->resourceOffset,\n"
            "                            mem ? mem->bo : NULL, b->memoryOffset, sz);\n"
            "      }\n"
            "   }\n\n"
            "   for (uint32_t i = 0; i < submit->image_opaque_bind_count; i++) {\n"
            "      const VkSparseImageOpaqueMemoryBindInfo *info = &submit->image_opaque_binds[i];\n"
            "      VK_FROM_HANDLE(tu_image, img, info->image);\n"
            "      struct tu_msm_sparse_emit_ctx ectx = { &ops, &img->vma };\n"
            "      for (uint32_t j = 0; j < info->bindCount; j++) {\n"
            "         const VkSparseMemoryBind *b = &info->pBinds[j];\n"
            "         if (b->flags & VK_SPARSE_MEMORY_BIND_METADATA_BIT)\n"
            "            continue;\n"
            "         VK_FROM_HANDLE(tu_device_memory, mem, b->memory);\n"
            "         uint64_t sz = align64(b->size, 4096ULL);\n"
            "         if (b->resourceOffset + sz > img->vma.size)\n"
            "            sz = img->vma.size - b->resourceOffset;\n"
            "         msm_sparse_emit_op(&ectx, b->resourceOffset,\n"
            "                            mem ? mem->bo : NULL, b->memoryOffset, sz);\n"
            "      }\n"
            "   }\n\n"
            "   for (uint32_t i = 0; i < submit->image_bind_count; i++) {\n"
            "      const VkSparseImageMemoryBindInfo *info = &submit->image_binds[i];\n"
            "      VK_FROM_HANDLE(tu_image, img, info->image);\n"
            "      struct tu_msm_sparse_emit_ctx ectx = { &ops, &img->vma };\n"
            "      for (uint32_t j = 0; j < info->bindCount; j++) {\n"
            "         tu_bind_sparse_image(dev, img, &info->pBinds[j], msm_sparse_emit_op, &ectx);\n"
            "      }\n"
            "   }\n\n"
            "   struct drm_msm_gem_submit_syncobj *in_syncobjs = NULL;\n"
            "   struct drm_msm_gem_submit_syncobj *out_syncobjs = NULL;\n"
            "   if (submit->wait_count) {\n"
            "      in_syncobjs = (struct drm_msm_gem_submit_syncobj *)vk_alloc(\n"
            "         &dev->vk.alloc, submit->wait_count * sizeof(*in_syncobjs),\n"
            "         8, VK_SYSTEM_ALLOCATION_SCOPE_DEVICE);\n"
            "      if (!in_syncobjs) {\n"
            "         util_dynarray_fini(&ops);\n"
            "         return vk_error(dev, VK_ERROR_OUT_OF_HOST_MEMORY);\n"
            "      }\n"
            "      for (uint32_t i = 0; i < submit->wait_count; i++) {\n"
            "         in_syncobjs[i] = (struct drm_msm_gem_submit_syncobj) {\n"
            "            .handle = tu_syncobj_from_vk_sync(submit->waits[i].sync),\n"
            "            .flags = 0,\n"
            "            .point = submit->waits[i].wait_value,\n"
            "         };\n"
            "      }\n"
            "   }\n"
            "   if (submit->signal_count) {\n"
            "      out_syncobjs = (struct drm_msm_gem_submit_syncobj *)vk_alloc(\n"
            "         &dev->vk.alloc, submit->signal_count * sizeof(*out_syncobjs),\n"
            "         8, VK_SYSTEM_ALLOCATION_SCOPE_DEVICE);\n"
            "      if (!out_syncobjs) {\n"
            "         vk_free(&dev->vk.alloc, in_syncobjs);\n"
            "         util_dynarray_fini(&ops);\n"
            "         return vk_error(dev, VK_ERROR_OUT_OF_HOST_MEMORY);\n"
            "      }\n"
            "      for (uint32_t i = 0; i < submit->signal_count; i++) {\n"
            "         out_syncobjs[i] = (struct drm_msm_gem_submit_syncobj) {\n"
            "            .handle = tu_syncobj_from_vk_sync(submit->signals[i].sync),\n"
            "            .flags = 0,\n"
            "            .point = submit->signals[i].signal_value,\n"
            "         };\n"
            "      }\n"
            "   }\n\n"
            "   const uint32_t max_chunk = 16384u;\n"
            "   uint32_t total_ops = util_dynarray_num_elements(&ops, struct drm_msm_vm_bind_op);\n"
            "   struct drm_msm_vm_bind_op *op_arr = (struct drm_msm_vm_bind_op *)ops.data;\n"
            "   VkResult res = VK_SUCCESS;\n\n"
            "   pthread_mutex_lock(&dev->submit_mutex);\n"
            "   uint32_t offset = 0;\n"
            "   do {\n"
            "      uint32_t n = MIN2(total_ops - offset, max_chunk);\n"
            "      bool first = (offset == 0);\n"
            "      bool last = (offset + n >= total_ops);\n"
            "      struct drm_msm_vm_bind req = {\n"
            "         .flags = 0,\n"
            "         .nr_ops = n,\n"
            "         .ops = n ? (uint64_t)(uintptr_t)(op_arr + offset) : 0ULL,\n"
            "         .nr_in_syncobjs = first ? submit->wait_count : 0u,\n"
            "         .nr_out_syncobjs = last ? submit->signal_count : 0u,\n"
            "         .in_syncobjs = (first && in_syncobjs) ? (uint64_t)(uintptr_t)in_syncobjs : 0ULL,\n"
            "         .out_syncobjs = (last && out_syncobjs) ? (uint64_t)(uintptr_t)out_syncobjs : 0ULL,\n"
            "         .syncobj_stride = sizeof(struct drm_msm_gem_submit_syncobj),\n"
            "         .pad = 0,\n"
            "      };\n"
            "      if (drmIoctl(dev->fd, DRM_IOCTL_MSM_VM_BIND, &req) != 0) {\n"
            "         mesa_loge(\"MSM_VM_BIND submit failed: %d (ops=%u)\", errno, n);\n"
            "         res = vk_device_set_lost(&dev->vk, \"MSM_VM_BIND failed: %d\", errno);\n"
            "         break;\n"
            "      }\n"
            "      offset += n;\n"
            "   } while (offset < total_ops);\n"
            "   pthread_mutex_unlock(&dev->submit_mutex);\n\n"
            "   vk_free(&dev->vk.alloc, in_syncobjs);\n"
            "   vk_free(&dev->vk.alloc, out_syncobjs);\n"
            "   util_dynarray_fini(&ops);\n"
            "   return res;\n"
            "}\n\n"
            "static VkResult\n"
            "msm_queue_submit(struct tu_queue *queue, struct vk_queue_submit *submit)\n"
            "{\n"
            "   if (submit->buffer_bind_count || submit->image_opaque_bind_count ||\n"
            "       submit->image_bind_count)\n"
            "      return msm_queue_submit_sparse(queue, submit);\n\n",
            "implement tu_sparse_vma_init/finish and msm_queue_submit_sparse via DRM_IOCTL_MSM_VM_BIND",
        )
        replace_once(
            tu_msm_cc,
            "   device->has_set_iova = !tu_drm_get_va_prop(device, &device->va_start,\n"
            "                                              &device->va_size);\n",
            "   device->has_set_iova = !tu_drm_get_va_prop(device, &device->va_start,\n"
            "                                              &device->va_size);\n\n"
            "   {\n"
            "      uint64_t param_val = 0;\n"
            "      device->has_vm_bind =\n"
            "         device->has_set_iova &&\n"
            "         (tu_drm_get_param(fd, MSM_PARAM_VM_BIND, &param_val) == 0 && param_val != 0);\n"
            "      device->highest_bank_bit =\n"
            "         (tu_drm_get_param(fd, MSM_PARAM_HIGHEST_BANK_BIT, &param_val) == 0 &&\n"
            "          param_val >= 13 && param_val <= 17) ? (unsigned)param_val : 16u;\n"
            "      device->ubwc_swizzle =\n"
            "         (tu_drm_get_param(fd, MSM_PARAM_UBWC_SWIZZLE, &param_val) == 0)\n"
            "            ? (unsigned)param_val : 0x6u;\n"
            "      device->macrotile_mode =\n"
            "         (tu_drm_get_param(fd, MSM_PARAM_MACROTILE_MODE, &param_val) == 0)\n"
            "            ? (unsigned)param_val : 1u;\n"
            "   }\n",
            "query MSM_PARAM_VM_BIND, HIGHEST_BANK_BIT, UBWC_SWIZZLE, MACROTILE_MODE in tu_knl_drm_msm_load",
        )

    # =========================================================================
    # 25. Adreno A7xx Hardware Conservative Rasterization (VK_EXT_conservative_rasterization)
    #     Backported from upstream Mesa Turnip (A7XX GRAS_SU_CONSERVATIVE_RAS_CNTL,
    #     PC_DGEN_SU_CONSERVATIVE_RAS_CNTL, RB_RENDER_CNTL.CONSERVATIVERASEN) ->
    #     unlocks hardware D3D12_CONSERVATIVE_RASTERIZATION_TIER_2 & DX12 FL 12_1!
    # =========================================================================
    if tu_dev_cc.is_file():
        replace_once(
            tu_dev_cc,
            "      .EXT_conditional_rendering = true,\n",
            "      .EXT_conditional_rendering = true,\n"
            "      .EXT_conservative_rasterization = fd_dev_gen(&device->dev_id) >= 7,\n",
            "enable VK_EXT_conservative_rasterization on Adreno A7xx+",
        )
        replace_once(
            tu_dev_cc,
            "   features->extendedDynamicState3ConservativeRasterizationMode = false;\n"
            "   features->extendedDynamicState3ExtraPrimitiveOverestimationSize = false;\n",
            "   features->extendedDynamicState3ConservativeRasterizationMode =\n"
            "      pdevice->vk.supported_extensions.EXT_conservative_rasterization;\n"
            "   features->extendedDynamicState3ExtraPrimitiveOverestimationSize =\n"
            "      pdevice->vk.supported_extensions.EXT_conservative_rasterization;\n",
            "expose EDS3 conservative rasterization dynamic state on A7xx+",
        )
        replace_once(
            tu_dev_cc,
            "   /* VK_KHR_maintenance6 */\n"
            "   props->blockTexelViewCompatibleMultipleLayers = true;\n",
            "   /* VK_EXT_conservative_rasterization */\n"
            "   props->primitiveOverestimationSize = 0.5 + 1.0 / 256.0;\n"
            "   props->maxExtraPrimitiveOverestimationSize = 0.5;\n"
            "   props->extraPrimitiveOverestimationSizeGranularity = 0.5;\n"
            "   props->primitiveUnderestimation = false;\n"
            "   props->conservativePointAndLineRasterization = false;\n"
            "   props->degenerateTrianglesRasterized = true;\n"
            "   props->degenerateLinesRasterized = false;\n"
            "   props->fullyCoveredFragmentShaderInputVariable = false;\n"
            "   props->conservativeRasterizationPostDepthCoverage = false;\n\n"
            "   /* VK_KHR_maintenance6 */\n"
            "   props->blockTexelViewCompatibleMultipleLayers = true;\n",
            "report Adreno A7xx conservative rasterization properties (Tier 2)",
        )

    tu_pipe_cc = root / "src/freedreno/vulkan/tu_pipeline.cc"
    if tu_pipe_cc.is_file():
        replace_once(
            tu_pipe_cc,
            "   MESA_VK_DYNAMIC_VP_DEPTH_CLIP_NEGATIVE_ONE_TO_ONE,\n"
            "   MESA_VK_DYNAMIC_RS_LINE_WIDTH,\n"
            "};",
            "   MESA_VK_DYNAMIC_VP_DEPTH_CLIP_NEGATIVE_ONE_TO_ONE,\n"
            "   MESA_VK_DYNAMIC_RS_LINE_WIDTH,\n"
            "   MESA_VK_DYNAMIC_RS_CONSERVATIVE_MODE,\n"
            "   MESA_VK_DYNAMIC_RS_EXTRA_PRIMITIVE_OVERESTIMATION_SIZE,\n"
            "};",
            "add conservative rasterization dynamic states to tu_rast_state",
        )
        replace_once(
            tu_pipe_cc,
            "   if (CHIP == A6XX) {\n"
            "      return 15 + (dev->physical_device->info->a6xx.has_shading_rate ? 8 : 0);\n"
            "   } else {\n"
            "      return 17;\n"
            "   }",
            "   if (CHIP == A6XX) {\n"
            "      return 15 + (dev->physical_device->info->a6xx.has_shading_rate ? 8 : 0);\n"
            "   } else {\n"
            "      return 31;\n"
            "   }",
            "reserve 14 extra dwords in tu6_rast_size<A7XX> for conservative rasterization regs",
        )
        replace_once(
            tu_pipe_cc,
            "   } else {\n"
            "      tu_cs_emit_regs(cs, A7XX_PC_RASTER_CNTL_V2(\n"
            "         .stream = rs->rasterization_stream,\n"
            "         .discard = rs->rasterizer_discard_enable));\n"
            "   }\n",
            "   } else {\n"
            "      bool conservative_ras_en =\n"
            "         rs->conservative_mode ==\n"
            "         VK_CONSERVATIVE_RASTERIZATION_MODE_OVERESTIMATE_EXT;\n"
            "      uint32_t shift_amount = conservative_ras_en\n"
            "         ? (rs->extra_primitive_overestimation_size != 0.0f ? 2u : 1u)\n"
            "         : 0u;\n"
            "      tu_cs_emit_regs(cs, A7XX_PC_RASTER_CNTL_V2(\n"
            "         .stream = rs->rasterization_stream,\n"
            "         .discard = rs->rasterizer_discard_enable));\n"
            "      tu_cs_emit_regs(cs, A6XX_PC_DGEN_SU_CONSERVATIVE_RAS_CNTL(conservative_ras_en));\n"
            "      tu_cs_emit_regs(cs, A6XX_GRAS_SU_CONSERVATIVE_RAS_CNTL(\n"
            "         .conservativerasen = conservative_ras_en,\n"
            "         .shiftamount = shift_amount));\n"
            "      tu_cs_emit_pkt7(cs, CP_COND_REG_EXEC, 2);\n"
            "      tu_cs_emit(cs, CP_COND_REG_EXEC_0_MODE(RENDER_MODE) |\n"
            "                     CP_COND_REG_EXEC_0_GMEM | CP_COND_REG_EXEC_0_SYSMEM);\n"
            "      tu_cs_emit(cs, RENDER_MODE_CP_COND_REG_EXEC_1_DWORDS(2));\n"
            "      tu_cs_emit_regs(cs, A7XX_RB_RENDER_CNTL(\n"
            "         .binning = false,\n"
            "         .raster_mode = TYPE_TILED,\n"
            "         .raster_direction = LR_TB,\n"
            "         .conservativerasen = conservative_ras_en));\n"
            "      tu_cs_emit_pkt7(cs, CP_COND_REG_EXEC, 2);\n"
            "      tu_cs_emit(cs, CP_COND_REG_EXEC_0_MODE(RENDER_MODE) |\n"
            "                     CP_COND_REG_EXEC_0_BINNING);\n"
            "      tu_cs_emit(cs, RENDER_MODE_CP_COND_REG_EXEC_1_DWORDS(2));\n"
            "      tu_cs_emit_regs(cs, A7XX_RB_RENDER_CNTL(\n"
            "         .binning = true,\n"
            "         .raster_mode = TYPE_TILED,\n"
            "         .raster_direction = LR_TB,\n"
            "         .conservativerasen = conservative_ras_en));\n"
            "   }\n",
            "emit A7XX hardware conservative rasterization regs in tu6_emit_rast",
        )

    if tu_cmd_cc.is_file():
        replace_once(
            tu_cmd_cc,
            "   tu_cs_emit_write_reg(cs, REG_A6XX_GRAS_SU_CONSERVATIVE_RAS_CNTL, 0);\n",
            "   tu_cs_emit_write_reg(cs, REG_A6XX_GRAS_SU_CONSERVATIVE_RAS_CNTL, 0);\n"
            "   if (CHIP >= A7XX)\n"
            "      tu_cs_emit_regs(cs, A6XX_PC_DGEN_SU_CONSERVATIVE_RAS_CNTL(false));\n",
            "reset PC_DGEN_SU_CONSERVATIVE_RAS_CNTL during A7XX command buffer init",
        )

    tu_blit_cc = root / "src/freedreno/vulkan/tu_clear_blit.cc"
    if tu_blit_cc.is_file():
        replace_once(
            tu_blit_cc,
            "   } else {\n"
            "      tu_cs_emit_regs(cs, A7XX_PC_RASTER_CNTL_V2());\n"
            "   }\n",
            "   } else {\n"
            "      tu_cs_emit_regs(cs, A7XX_PC_RASTER_CNTL_V2());\n"
            "      tu_cs_emit_regs(cs, A6XX_PC_DGEN_SU_CONSERVATIVE_RAS_CNTL(false));\n"
            "      tu_cs_emit_regs(cs, A6XX_GRAS_SU_CONSERVATIVE_RAS_CNTL());\n"
            "   }\n",
            "reset conservative rasterization regs in A7XX 3D blit path",
        )

    # 27. Align Turnip Vulkan reported heap size on Windows with Adreno740 KMD MsmMaxBoBytes()
    #     app-usable softCap (~3294 MiB on 8 GB SKU instead of 75% RAM = 5325 MiB) so Vulkan &
    #     vkd3d-proton apps know the honest GPU budget and don't slam into the KMD hard cap.
    tu_dev_cc = root / "src/freedreno/vulkan/tu_device.cc"
    if tu_dev_cc.is_file():
        replace_once(
            tu_dev_cc,
            "   uint64_t available_ram;\n"
            "   if (total_ram <= 4ull * 1024ull * 1024ull * 1024ull)\n"
            "      available_ram = total_ram / 2;\n"
            "   else\n"
            "      available_ram = total_ram * 3 / 4;\n",
            "   uint64_t available_ram;\n"
            "#if DETECT_OS_WINDOWS\n"
            "   /* Match Adreno740 KMD MsmMaxBoBytes() app-usable softCap (50% WDDM UMA spec\n"
            "    * minus 256 MiB protected DWM/system headroom reserve). */\n"
            "   uint64_t kmd_cap = total_ram / 2ull;\n"
            "   if (kmd_cap < 1536ull * 1024ull * 1024ull)\n"
            "      kmd_cap = 1536ull * 1024ull * 1024ull;\n"
            "   available_ram = kmd_cap - (256ull * 1024ull * 1024ull);\n"
            "#else\n"
            "   if (total_ram <= 4ull * 1024ull * 1024ull * 1024ull)\n"
            "      available_ram = total_ram / 2;\n"
            "   else\n"
            "      available_ram = total_ram * 3 / 4;\n"
            "#endif\n",
            "align Turnip Vulkan system heap size on Windows with KMD app softCap",
        )

    # 28. Fix upstream Turnip tu_setup_pvtmem() OOM NULL-deref bug:
    #     Upstream freed pvtmem_bo->bo and overwrote per_fiber_size BEFORE tu_bo_init_new()
    #     succeeded, so an OOM left pvtmem_bo->bo == NULL with enlarged per_fiber_size, causing
    #     the next shader using pvtmem to skip realloc and crash in tu_bo_get_ref(NULL).
    tu_shader_cc = root / "src/freedreno/vulkan/tu_shader.cc"
    if tu_shader_cc.is_file():
        replace_once(
            tu_shader_cc,
            "   if (pvtmem_bo->per_fiber_size < pvtmem_bytes) {\n"
            "      if (pvtmem_bo->bo)\n"
            "         tu_bo_finish(dev, pvtmem_bo->bo);\n"
            "\n"
            "      pvtmem_bo->per_fiber_size =\n"
            "         util_next_power_of_two(ALIGN(pvtmem_bytes, 512));\n"
            "      pvtmem_bo->per_sp_size =\n"
            "         ALIGN(pvtmem_bo->per_fiber_size *\n"
            "                  dev->physical_device->info->fibers_per_sp,\n"
            "               1 << 12);\n"
            "      uint32_t total_size =\n"
            "         dev->physical_device->info->num_sp_cores * pvtmem_bo->per_sp_size;\n"
            "\n"
            "      VkResult result = tu_bo_init_new(dev, NULL, &pvtmem_bo->bo, total_size,\n"
            "                                       TU_BO_ALLOC_INTERNAL_RESOURCE, \"pvtmem\");\n"
            "      if (result != VK_SUCCESS) {\n"
            "         mtx_unlock(&pvtmem_bo->mtx);\n"
            "         return result;\n"
            "      }\n"
            "   }\n",
            "   if (pvtmem_bo->per_fiber_size < pvtmem_bytes || !pvtmem_bo->bo) {\n"
            "      uint32_t new_per_fiber_size =\n"
            "         util_next_power_of_two(ALIGN(pvtmem_bytes, 512));\n"
            "      uint32_t new_per_sp_size =\n"
            "         ALIGN(new_per_fiber_size *\n"
            "                  dev->physical_device->info->fibers_per_sp,\n"
            "               1 << 12);\n"
            "      uint32_t total_size =\n"
            "         dev->physical_device->info->num_sp_cores * new_per_sp_size;\n"
            "\n"
            "      struct tu_bo *new_bo = NULL;\n"
            "      VkResult result = tu_bo_init_new(dev, NULL, &new_bo, total_size,\n"
            "                                       TU_BO_ALLOC_INTERNAL_RESOURCE, \"pvtmem\");\n"
            "      if (result != VK_SUCCESS) {\n"
            "         mtx_unlock(&pvtmem_bo->mtx);\n"
            "         return result;\n"
            "      }\n"
            "\n"
            "      if (pvtmem_bo->bo)\n"
            "         tu_bo_finish(dev, pvtmem_bo->bo);\n"
            "\n"
            "      pvtmem_bo->bo = new_bo;\n"
            "      pvtmem_bo->per_fiber_size = new_per_fiber_size;\n"
            "      pvtmem_bo->per_sp_size = new_per_sp_size;\n"
            "   }\n",
            "fix tu_setup_pvtmem OOM NULL-deref by committing new BO and sizes only on success",
        )

    # 55. Native VK_KHR_external_memory_win32 (OPAQUE_WIN32_KMT_BIT) over MSM GEM FLINK/OPEN
    # Enables true zero-copy WDDM Primary & shared texture interop (D3D12 / D3D11On12 / D3D9On12)
    # where Turnip VkImage directly renders into the WDDM KMT allocation's MSM GEM BO.
    replace_once(
        tu_dev_cc,
        "      .KHR_external_memory_fd = true,\n",
        "      .KHR_external_memory_fd = true,\n"
        "#ifdef VK_USE_PLATFORM_WIN32_KHR\n"
        "      .KHR_external_memory_win32 = true,\n"
        "#endif\n",
        "expose VK_KHR_external_memory_win32 on Windows",
    )
    replace_once(
        tu_dev_cc,
        "   const VkImportMemoryFdInfoKHR *fd_info =\n"
        "      vk_find_struct_const(pAllocateInfo->pNext, IMPORT_MEMORY_FD_INFO_KHR);\n\n"
        "   if (fd_info && fd_info->handleType) {",
        "   const VkImportMemoryFdInfoKHR *fd_info =\n"
        "      vk_find_struct_const(pAllocateInfo->pNext, IMPORT_MEMORY_FD_INFO_KHR);\n"
        "#ifdef VK_USE_PLATFORM_WIN32_KHR\n"
        "   const VkImportMemoryWin32HandleInfoKHR *win32_info =\n"
        "      vk_find_struct_const(pAllocateInfo->pNext, IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR);\n"
        "#endif\n\n"
        "   if (fd_info && fd_info->handleType) {",
        "parse VkImportMemoryWin32HandleInfoKHR in tu_AllocateMemory",
    )
    replace_once(
        tu_dev_cc,
        "   } else if (mem->vk.ahardware_buffer) {",
        "#ifdef VK_USE_PLATFORM_WIN32_KHR\n"
        "   } else if (win32_info && win32_info->handleType) {\n"
        "      uintptr_t raw_handle = (uintptr_t)win32_info->handle;\n"
        "      if (win32_info->handleType != VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT ||\n"
        "          raw_handle == 0 || raw_handle > 0x3fffffffu) {\n"
        "         result = vk_error(device, VK_ERROR_INVALID_EXTERNAL_HANDLE);\n"
        "      } else {\n"
        "         result = tu_bo_init_dmabuf(device, &mem->bo,\n"
        "                                    pAllocateInfo->allocationSize,\n"
        "                                    (int)(uint32_t)raw_handle);\n"
        "      }\n"
        "#endif\n"
        "   } else if (mem->vk.ahardware_buffer) {",
        "import OPAQUE_WIN32_KMT GEM handle in tu_AllocateMemory",
    )
    replace_once(
        tu_dev_cc,
        "      const VkExportMemoryAllocateInfo *export_info =\n"
        "         vk_find_struct_const(pAllocateInfo->pNext, EXPORT_MEMORY_ALLOCATE_INFO);\n"
        "      if (export_info && (export_info->handleTypes &\n"
        "                          (VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT |\n"
        "                           VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT)))\n"
        "         alloc_flags |= TU_BO_ALLOC_SHAREABLE;",
        "      const VkExportMemoryAllocateInfo *export_info =\n"
        "         vk_find_struct_const(pAllocateInfo->pNext, EXPORT_MEMORY_ALLOCATE_INFO);\n"
        "      if (export_info && (export_info->handleTypes &\n"
        "                          (VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT |\n"
        "                           VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT\n"
        "#ifdef VK_USE_PLATFORM_WIN32_KHR\n"
        "                           | VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT\n"
        "#endif\n"
        "                           )))\n"
        "         alloc_flags |= TU_BO_ALLOC_SHAREABLE;",
        "mark OPAQUE_WIN32_KMT exported allocations shareable in tu_AllocateMemory",
    )
    replace_once(
        tu_dev_cc,
        "VKAPI_ATTR VkResult VKAPI_CALL\n"
        "tu_GetMemoryFdPropertiesKHR(VkDevice _device,\n"
        "                            VkExternalMemoryHandleTypeFlagBits handleType,\n"
        "                            int fd,\n"
        "                            VkMemoryFdPropertiesKHR *pMemoryFdProperties)\n"
        "{\n"
        "   VK_FROM_HANDLE(tu_device, device, _device);\n"
        "   assert(handleType == VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT);\n"
        "   pMemoryFdProperties->memoryTypeBits =\n"
        "      (1 << device->physical_device->memory.type_count) - 1;\n"
        "   return VK_SUCCESS;\n"
        "}",
        "VKAPI_ATTR VkResult VKAPI_CALL\n"
        "tu_GetMemoryFdPropertiesKHR(VkDevice _device,\n"
        "                            VkExternalMemoryHandleTypeFlagBits handleType,\n"
        "                            int fd,\n"
        "                            VkMemoryFdPropertiesKHR *pMemoryFdProperties)\n"
        "{\n"
        "   VK_FROM_HANDLE(tu_device, device, _device);\n"
        "   assert(handleType == VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT);\n"
        "   pMemoryFdProperties->memoryTypeBits =\n"
        "      (1 << device->physical_device->memory.type_count) - 1;\n"
        "   return VK_SUCCESS;\n"
        "}\n\n"
        "#ifdef VK_USE_PLATFORM_WIN32_KHR\n"
        "VKAPI_ATTR VkResult VKAPI_CALL\n"
        "tu_GetMemoryWin32HandleKHR(VkDevice _device,\n"
        "                           const VkMemoryGetWin32HandleInfoKHR *pGetWin32HandleInfo,\n"
        "                           HANDLE *pHandle)\n"
        "{\n"
        "   VK_FROM_HANDLE(tu_device, device, _device);\n"
        "   VK_FROM_HANDLE(tu_device_memory, memory, pGetWin32HandleInfo->memory);\n\n"
        "   if (pGetWin32HandleInfo->handleType != VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT)\n"
        "      return vk_error(device, VK_ERROR_FEATURE_NOT_PRESENT);\n"
        "   if (!memory || !memory->bo)\n"
        "      return vk_error(device, VK_ERROR_INVALID_EXTERNAL_HANDLE);\n\n"
        "   int flink_name = tu_bo_export_dmabuf(device, memory->bo);\n"
        "   if (flink_name <= 0)\n"
        "      return vk_error(device, VK_ERROR_OUT_OF_DEVICE_MEMORY);\n\n"
        "   *pHandle = (HANDLE)(uintptr_t)(uint32_t)flink_name;\n\n"
        "   if (memory->image) {\n"
        "      struct fdl_layout *l = &memory->image->layout[0];\n"
        "      uint64_t modifier = DRM_FORMAT_MOD_LINEAR;\n"
        "      if (l->ubwc)\n"
        "         modifier = DRM_FORMAT_MOD_QCOM_COMPRESSED;\n"
        "      else if (l->tile_mode == 2)\n"
        "         modifier = DRM_FORMAT_MOD_QCOM_TILED2;\n"
        "      else if (l->tile_mode == 3)\n"
        "         modifier = DRM_FORMAT_MOD_QCOM_TILED3;\n"
        "      struct fdl_metadata metadata = { .modifier = modifier };\n"
        "      tu_bo_set_metadata(device, memory->bo, &metadata, sizeof(metadata));\n"
        "   }\n"
        "   return VK_SUCCESS;\n"
        "}\n\n"
        "VKAPI_ATTR VkResult VKAPI_CALL\n"
        "tu_GetMemoryWin32HandlePropertiesKHR(VkDevice _device,\n"
        "                                     VkExternalMemoryHandleTypeFlagBits handleType,\n"
        "                                     HANDLE handle,\n"
        "                                     VkMemoryWin32HandlePropertiesKHR *pMemoryWin32HandleProperties)\n"
        "{\n"
        "   VK_FROM_HANDLE(tu_device, device, _device);\n"
        "   if (handleType != VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT || handle == NULL)\n"
        "      return vk_error(device, VK_ERROR_INVALID_EXTERNAL_HANDLE);\n"
        "   pMemoryWin32HandleProperties->memoryTypeBits =\n"
        "      (1u << device->physical_device->memory.type_count) - 1u;\n"
        "   return VK_SUCCESS;\n"
        "}\n"
        "#endif",
        "implement tu_GetMemoryWin32HandleKHR and tu_GetMemoryWin32HandlePropertiesKHR",
    )

    tu_formats_cc = root / "src/freedreno/vulkan/tu_formats.cc"
    replace_once(
        tu_formats_cc,
        "   case VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT:",
        "#ifdef VK_USE_PLATFORM_WIN32_KHR\n"
        "   case VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT:\n"
        "      if (pImageFormatInfo->type != VK_IMAGE_TYPE_2D)\n"
        "         return vk_errorf(physical_device, VK_ERROR_FORMAT_NOT_SUPPORTED,\n"
        "                          \"OPAQUE_WIN32_KMT unsupported for VkImageType(%d)\",\n"
        "                          pImageFormatInfo->type);\n"
        "      flags = VK_EXTERNAL_MEMORY_FEATURE_DEDICATED_ONLY_BIT |\n"
        "              VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT |\n"
        "              VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;\n"
        "      compat_flags = export_flags = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT;\n"
        "      break;\n"
        "#endif\n"
        "   case VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT:",
        "advertise OPAQUE_WIN32_KMT external image format support in tu_formats.cc",
    )

    tu_buffer_cc = root / "src/freedreno/vulkan/tu_buffer.cc"
    replace_once(
        tu_buffer_cc,
        "   case VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT:\n"
        "      flags = VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;\n"
        "      compat_flags = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;\n"
        "      break;",
        "   case VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT:\n"
        "      flags = VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;\n"
        "      compat_flags = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;\n"
        "      break;\n"
        "#ifdef VK_USE_PLATFORM_WIN32_KHR\n"
        "   case VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT:\n"
        "      flags = VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT |\n"
        "              VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;\n"
        "      compat_flags = export_flags = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT;\n"
        "      break;\n"
        "#endif",
        "advertise OPAQUE_WIN32_KMT external buffer support in tu_buffer.cc",
    )

    # Note: msm_bo_init_dmabuf in tu_knl_drm_msm.cc is already unified under #ifdef FD_WDDM
    # in patch #14 above to import both raw OPAQUE_WIN32_KMT GEM flink names and WSI
    # (0x40000000 | name) tokens via DRM_IOCTL_GEM_OPEN with refcounted tu_bo reuse.

    tu_drm_cc = root / "src/freedreno/vulkan/tu_knl_drm.cc"
    replace_once(
        tu_drm_cc,
        "int\n"
        "tu_drm_export_dmabuf(struct tu_device *dev, struct tu_bo *bo)\n"
        "{\n"
        "   int prime_fd;\n"
        "   int ret = drmPrimeHandleToFD(dev->fd, bo->gem_handle,\n"
        "                                DRM_CLOEXEC | DRM_RDWR, &prime_fd);\n\n"
        "   return ret == 0 ? prime_fd : -1;\n"
        "}",
        "int\n"
        "tu_drm_export_dmabuf(struct tu_device *dev, struct tu_bo *bo)\n"
        "{\n"
        "#ifdef FD_WDDM\n"
        "   struct drm_gem_flink gf = {};\n"
        "   gf.handle = bo->gem_handle;\n"
        "   int ret = drmIoctl(dev->fd, DRM_IOCTL_GEM_FLINK, &gf);\n"
        "   return ret == 0 ? (int)gf.name : -1;\n"
        "#else\n"
        "   int prime_fd;\n"
        "   int ret = drmPrimeHandleToFD(dev->fd, bo->gem_handle,\n"
        "                                DRM_CLOEXEC | DRM_RDWR, &prime_fd);\n\n"
        "   return ret == 0 ? prime_fd : -1;\n"
        "#endif\n"
        "}",
        "export MSM GEM flink name via DRM_IOCTL_GEM_FLINK in tu_drm_export_dmabuf under FD_WDDM",
    )

    # =========================================================================
    # 30. Turnip D3D12 stability & feature fixes (64 KiB Windows GPU VA alignment,
    #     SPIR-V NULL SSA call params + NIR lowering + 3D image r3d_ops blit/copy/clear,
    #     VK_EXT_image_sliced_view_of_3d, and 8192 custom border colors).
    # =========================================================================

    # 30a. 64 KiB Windows GPU VA alignment in tu_allocate_userspace_iova (D3D12 buffer alignment)
    replace_once(
        tu_drm_cc,
        "   *iova = 0;\n\n"
        "   if (flags & TU_BO_ALLOC_REPLAYABLE) {\n"
        "      if (client_iova) {\n"
        "         if (util_vma_heap_alloc_addr(&dev->vma, client_iova, size)) {\n"
        "            *iova = client_iova;\n"
        "         } else {\n"
        "            return VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS;\n"
        "         }\n"
        "      } else {\n"
        "         /* We have to separate replayable IOVAs from ordinary one in order to\n"
        "          * for them not to clash. The easiest way to do this is to allocate\n"
        "          * them from the other end of the address space.\n"
        "          */\n"
        "         dev->vma.alloc_high = true;\n"
        "         *iova = util_vma_heap_alloc(&dev->vma, size, os_page_size);\n"
        "      }\n"
        "   } else {\n"
        "      dev->vma.alloc_high = false;\n"
        "      *iova = util_vma_heap_alloc(&dev->vma, size, os_page_size);\n"
        "   }",
        "   *iova = 0;\n"
        "   uint64_t alignment = os_page_size;\n"
        "#ifdef _WIN32\n"
        "   /* D3D12 buffer addresses require 64 KiB alignment independently of CPU page size. */\n"
        "   alignment = MAX2(alignment, 65536);\n"
        "#endif\n\n"
        "   if (flags & TU_BO_ALLOC_REPLAYABLE) {\n"
        "      if (client_iova) {\n"
        "         if (util_vma_heap_alloc_addr(&dev->vma, client_iova, size)) {\n"
        "            *iova = client_iova;\n"
        "         } else {\n"
        "            return VK_ERROR_INVALID_OPAQUE_CAPTURE_ADDRESS;\n"
        "         }\n"
        "      } else {\n"
        "         /* We have to separate replayable IOVAs from ordinary one in order to\n"
        "          * for them not to clash. The easiest way to do this is to allocate\n"
        "          * them from the other end of the address space.\n"
        "          */\n"
        "         dev->vma.alloc_high = true;\n"
        "         *iova = util_vma_heap_alloc(&dev->vma, size, alignment);\n"
        "      }\n"
        "   } else {\n"
        "      dev->vma.alloc_high = false;\n"
        "      *iova = util_vma_heap_alloc(&dev->vma, size, alignment);\n"
        "   }",
        "align Windows Turnip GPU virtual addresses to 64 KiB in tu_allocate_userspace_iova",
    )

    # 30b. Increase custom border color capacity to 8192 (4 full D3D12 sampler heaps)
    if tu_dev_h.is_file():
        replace_once(
            tu_dev_h,
            "#define TU_BORDER_COLOR_COUNT 4096\n",
            "#define TU_BORDER_COLOR_COUNT 8192\n",
            "increase TU_BORDER_COLOR_COUNT from 4096 to 8192 for D3D12 sampler heaps",
        )

    # 30c. Guard NULL SSA function call parameters in SPIR-V -> NIR (vtn_cfg.c)
    vtn_cfg_c = root / "src/compiler/spirv/vtn_cfg.c"
    if vtn_cfg_c.is_file():
        replace_once(
            vtn_cfg_c,
            "   if (glsl_type_is_vector_or_scalar(value->type)) {\n"
            "      call->params[(*param_idx)++] = nir_src_for_ssa(value->def);\n"
            "   } else {",
            "   if (glsl_type_is_vector_or_scalar(value->type)) {\n"
            "      nir_def *def = value->def;\n"
            "      if (!def) {\n"
            "         def = nir_imm_zero(&b->nb, glsl_get_vector_elements(value->type),\n"
            "                            glsl_get_bit_size(value->type));\n"
            "      }\n"
            "      call->params[(*param_idx)++] = nir_src_for_ssa(def);\n"
            "   } else {",
            "guard NULL SSA value->def in vtn_ssa_value_add_to_call_params",
        )
        replace_once(
            vtn_cfg_c,
            "   for (unsigned i = 0; i < vtn_callee->type->length; i++) {\n"
            "      vtn_ssa_value_add_to_call_params(b, vtn_ssa_value(b, w[4 + i]),\n"
            "                                       call, &param_idx);\n"
            "   }\n"
            "   assert(param_idx == call->num_params);",
            "   for (unsigned i = 0; i < vtn_callee->type->length; i++) {\n"
            "      vtn_ssa_value_add_to_call_params(b, vtn_ssa_value(b, w[4 + i]),\n"
            "                                       call, &param_idx);\n"
            "   }\n"
            "   for (unsigned i = 0; i < call->num_params; i++) {\n"
            "      const struct glsl_type *type = call->callee->params[i].type;\n"
            "      if (!call->params[i].ssa && glsl_type_is_vector_or_scalar(type)) {\n"
            "         call->params[i] = nir_src_for_ssa(nir_imm_zero(\n"
            "            &b->nb, glsl_get_vector_elements(type), glsl_get_bit_size(type)));\n"
            "      }\n"
            "   }\n"
            "   assert(param_idx == call->num_params);",
            "fill missing vector/scalar SSA call params with zero in vtn_handle_function_call",
        )

    # 30d. Stabilize Turnip NIR lowering and guard NULL nir in compute pipeline creation
    if tu_shader_cc.is_file():
        replace_once(
            tu_shader_cc,
            "   NIR_PASS_V(nir, nir_lower_global_vars_to_local);\n",
            "   NIR_PASS_V(nir, nir_lower_global_vars_to_local);\n"
            "   NIR_PASS_V(nir, nir_lower_variable_initializers, nir_var_function_temp);\n"
            "   NIR_PASS_V(nir, nir_lower_returns);\n"
            "   NIR_PASS_V(nir, nir_inline_functions);\n"
            "   NIR_PASS_V(nir, nir_lower_undef_to_zero);\n",
            "lower function temp initializers, returns, inlines, and undefs in tu_spirv_to_nir",
        )
    if tu_pipe_cc.is_file():
        replace_once(
            tu_pipe_cc,
            "      nir_shader *nir = tu_spirv_to_nir(dev, pipeline_mem_ctx, stage_info,\n"
            "                                        MESA_SHADER_COMPUTE);\n\n"
            "      nir_initial_disasm = executable_info ?",
            "      nir_shader *nir = tu_spirv_to_nir(dev, pipeline_mem_ctx, stage_info,\n"
            "                                        MESA_SHADER_COMPUTE);\n"
            "      if (!nir) {\n"
            "         result = VK_ERROR_INVALID_SHADER_NV;\n"
            "         goto fail;\n"
            "      }\n\n"
            "      nir_initial_disasm = executable_info ?",
            "guard NULL nir in tu_compute_pipeline_create",
        )

    # 30e. Force r3d_ops for VK_IMAGE_TYPE_3D in Turnip blit/copy/clear paths
    if tu_blit_cc.is_file():
        replace_once(
            tu_blit_cc,
            "   unsigned blit_param = rotate[mirror_y][mirror_x];\n"
            "   if (dst_image->layout[0].nr_samples > 1 ||\n"
            "       src_image->vk.format == VK_FORMAT_BC1_RGB_UNORM_BLOCK ||",
            "   unsigned blit_param = rotate[mirror_y][mirror_x];\n"
            "   if (dst_image->vk.image_type == VK_IMAGE_TYPE_3D ||\n"
            "       src_image->vk.image_type == VK_IMAGE_TYPE_3D ||\n"
            "       dst_image->layout[0].nr_samples > 1 ||\n"
            "       src_image->vk.format == VK_FORMAT_BC1_RGB_UNORM_BLOCK ||",
            "force r3d_ops for 3D images in tu6_blit_image",
        )
        replace_once(
            tu_blit_cc,
            "   enum pipe_format src_format =\n"
            "      copy_format(dst_image->vk.format, info->imageSubresource.aspectMask);\n"
            "   enum pipe_format dst_format =\n"
            "      copy_format(dst_image->vk.format, info->imageSubresource.aspectMask);\n"
            "   const struct blit_ops *ops = &r2d_ops<CHIP>;",
            "   enum pipe_format src_format =\n"
            "      copy_format(dst_image->vk.format, info->imageSubresource.aspectMask);\n"
            "   enum pipe_format dst_format =\n"
            "      copy_format(dst_image->vk.format, info->imageSubresource.aspectMask);\n"
            "   const struct blit_ops *ops =\n"
            "      dst_image->vk.image_type == VK_IMAGE_TYPE_3D ? &r3d_ops<CHIP> : &r2d_ops<CHIP>;",
            "force r3d_ops for 3D images in tu_copy_buffer_to_image",
        )
        replace_once(
            tu_blit_cc,
            "   enum pipe_format dst_format =\n"
            "      copy_format(src_image->vk.format, info->imageSubresource.aspectMask);\n"
            "   enum pipe_format src_format =\n"
            "      copy_format(src_image->vk.format, info->imageSubresource.aspectMask);\n"
            "   const struct blit_ops *ops = &r2d_ops<CHIP>;",
            "   enum pipe_format dst_format =\n"
            "      copy_format(src_image->vk.format, info->imageSubresource.aspectMask);\n"
            "   enum pipe_format src_format =\n"
            "      copy_format(src_image->vk.format, info->imageSubresource.aspectMask);\n"
            "   const struct blit_ops *ops =\n"
            "      src_image->vk.image_type == VK_IMAGE_TYPE_3D ? &r3d_ops<CHIP> : &r2d_ops<CHIP>;",
            "force r3d_ops for 3D images in tu_copy_image_to_buffer",
        )
        replace_once(
            tu_blit_cc,
            "   const struct blit_ops *ops = &r2d_ops<CHIP>;\n"
            "   struct tu_cs *cs = &cmd->cs;\n\n"
            "   if (dst_image->layout[0].nr_samples > 1)\n"
            "      ops = &r3d_ops<CHIP>;",
            "   const struct blit_ops *ops = &r2d_ops<CHIP>;\n"
            "   struct tu_cs *cs = &cmd->cs;\n\n"
            "   if (src_image->vk.image_type == VK_IMAGE_TYPE_3D ||\n"
            "       dst_image->vk.image_type == VK_IMAGE_TYPE_3D ||\n"
            "       dst_image->layout[0].nr_samples > 1)\n"
            "      ops = &r3d_ops<CHIP>;",
            "force r3d_ops for 3D images in tu_copy_image_to_image",
        )
        replace_once(
            tu_blit_cc,
            "   const struct blit_ops *ops = image->layout[0].nr_samples > 1 ? &r3d_ops<CHIP> : &r2d_ops<CHIP>;\n",
            "   const struct blit_ops *ops =\n"
            "      image->vk.image_type == VK_IMAGE_TYPE_3D ||\n"
            "      image->layout[0].nr_samples > 1 ? &r3d_ops<CHIP> : &r2d_ops<CHIP>;\n",
            "force r3d_ops for 3D images in clear_image",
        )
        replace_once(
            tu_blit_cc,
            "      ops->coords(cmd, cs, (VkOffset2D) {}, blt_no_coord, (VkExtent2D) {\n"
            "                     u_minify(image->layout[0].width0, range->baseMipLevel + j),\n"
            "                     u_minify(image->layout[0].height0, range->baseMipLevel + j)\n"
            "                  });\n\n"
            "      struct fdl6_view dst;\n"
            "      const VkImageSubresourceLayers subresource = {\n"
            "         .aspectMask = aspect_mask,\n"
            "         .mipLevel = range->baseMipLevel + j,\n"
            "         .baseArrayLayer = range->baseArrayLayer,\n"
            "         .layerCount = 1,\n"
            "      };\n"
            "      tu_image_view_copy_blit<CHIP>(&dst, image, format, &subresource, 0, false);\n\n"
            "      for (uint32_t i = 0; i < layer_count; i++) {\n"
            "         ops->dst(cs, &dst, i, format);\n"
            "         ops->run(cmd, cs);\n"
            "      }",
            "      uint32_t width =\n"
            "         u_minify(image->layout[0].width0, range->baseMipLevel + j);\n"
            "      uint32_t height =\n"
            "         u_minify(image->layout[0].height0, range->baseMipLevel + j);\n\n"
            "      if (ops != &r3d_ops<CHIP>) {\n"
            "         ops->coords(cmd, cs, (VkOffset2D) {}, blt_no_coord,\n"
            "                     (VkExtent2D) { width, height });\n"
            "      }\n\n"
            "      struct fdl6_view dst;\n"
            "      const VkImageSubresourceLayers subresource = {\n"
            "         .aspectMask = aspect_mask,\n"
            "         .mipLevel = range->baseMipLevel + j,\n"
            "         .baseArrayLayer = range->baseArrayLayer,\n"
            "         .layerCount = 1,\n"
            "      };\n"
            "      tu_image_view_copy_blit<CHIP>(&dst, image, format, &subresource, 0, false);\n\n"
            "      for (uint32_t i = 0; i < layer_count; i++) {\n"
            "         if (ops == &r3d_ops<CHIP>) {\n"
            "            const float coords[] = {\n"
            "               0, 0, 0, 0,\n"
            "               (float)width, (float)height, 0, 1,\n"
            "            };\n"
            "            r3d_coords_raw(cmd, cs, coords);\n"
            "         }\n"
            "         ops->dst(cs, &dst, i, format);\n"
            "         ops->run(cmd, cs);\n"
            "      }",
            "emit per-slice r3d_coords_raw for 3D r3d_ops clear_image",
        )

    # 30f. Support VK_EXT_image_sliced_view_of_3d (D3D12 sliced 3D UAV views)
    if fdl_h.is_file():
        replace_once(
            fdl_h,
            "   uint32_t base_array_layer;\n"
            "   uint32_t layer_count;\n"
            "   float min_lod_clamp;",
            "   uint32_t base_array_layer;\n"
            "   uint32_t layer_count;\n"
            "   uint32_t storage_z_slice_offset;\n"
            "   uint32_t storage_z_slice_count;\n"
            "   float min_lod_clamp;",
            "add storage_z_slice_offset/count to struct fdl_view_args",
        )
    fd6_view_c = root / "src/freedreno/fdl/fd6_view.c"
    if fd6_view_c.is_file():
        replace_once(
            fd6_view_c,
            "   memset(view->storage_descriptor, 0, sizeof(view->storage_descriptor));\n\n"
            "   view->storage_descriptor[0] =\n"
            "      A6XX_TEX_CONST_0_FMT(storage_format) |\n"
            "      COND(util_format_is_srgb(args->format), A6XX_TEX_CONST_0_SRGB) |\n"
            "      fdl6_texswiz(args, has_z24uint_s8uint) |\n"
            "      A6XX_TEX_CONST_0_TILE_MODE(tile_mode) |\n"
            "      A6XX_TEX_CONST_0_SWAP(color_swap);\n"
            "   view->storage_descriptor[1] = view->descriptor[1];\n"
            "   view->storage_descriptor[2] =\n"
            "      A6XX_TEX_CONST_2_PITCH(pitch) |\n"
            "      A6XX_TEX_CONST_2_TYPE(fdl6_tex_type(args->type, true));\n"
            "   view->storage_descriptor[3] = view->descriptor[3];\n"
            "   view->storage_descriptor[4] = base_addr;\n"
            "   view->storage_descriptor[5] = (base_addr >> 32) | A6XX_TEX_CONST_5_DEPTH(storage_depth);\n"
            "   for (unsigned i = 6; i <= 10; i++)\n"
            "      view->storage_descriptor[i] = view->descriptor[i];",
            "   uint64_t storage_base_addr = base_addr;\n"
            "   uint64_t storage_ubwc_addr = ubwc_addr;\n"
            "   if (args->type == FDL_VIEW_TYPE_3D && args->storage_z_slice_count) {\n"
            "      assert(args->storage_z_slice_offset < storage_depth);\n"
            "      assert(args->storage_z_slice_count <= storage_depth - args->storage_z_slice_offset);\n"
            "      storage_depth = args->storage_z_slice_count;\n"
            "      storage_base_addr += (uint64_t)args->storage_z_slice_offset * layer_size;\n"
            "      storage_ubwc_addr += (uint64_t)args->storage_z_slice_offset * layout->ubwc_layer_size;\n"
            "   }\n\n"
            "   memset(view->storage_descriptor, 0, sizeof(view->storage_descriptor));\n\n"
            "   view->storage_descriptor[0] =\n"
            "      A6XX_TEX_CONST_0_FMT(storage_format) |\n"
            "      COND(util_format_is_srgb(args->format), A6XX_TEX_CONST_0_SRGB) |\n"
            "      fdl6_texswiz(args, has_z24uint_s8uint) |\n"
            "      A6XX_TEX_CONST_0_TILE_MODE(tile_mode) |\n"
            "      A6XX_TEX_CONST_0_SWAP(color_swap);\n"
            "   view->storage_descriptor[1] = view->descriptor[1];\n"
            "   view->storage_descriptor[2] =\n"
            "      A6XX_TEX_CONST_2_PITCH(pitch) |\n"
            "      A6XX_TEX_CONST_2_TYPE(fdl6_tex_type(args->type, true));\n"
            "   view->storage_descriptor[3] = view->descriptor[3];\n"
            "   view->storage_descriptor[4] = storage_base_addr;\n"
            "   view->storage_descriptor[5] = (storage_base_addr >> 32) | A6XX_TEX_CONST_5_DEPTH(storage_depth);\n"
            "   for (unsigned i = 6; i <= 10; i++)\n"
            "      view->storage_descriptor[i] = view->descriptor[i];\n"
            "   if (ubwc_enabled) {\n"
            "      view->storage_descriptor[7] = storage_ubwc_addr;\n"
            "      view->storage_descriptor[8] = storage_ubwc_addr >> 32;\n"
            "   }",
            "offset storage_descriptor base/ubwc addresses and depth for sliced 3D views in fd6_view.c",
        )
    if tu_dev_cc.is_file():
        replace_once(
            tu_dev_cc,
            "      .EXT_image_2d_view_of_3d = true,\n"
            "      .EXT_image_drm_format_modifier = true,\n"
            "      .EXT_image_robustness = true,\n"
            "      .EXT_image_view_min_lod = true,",
            "      .EXT_image_2d_view_of_3d = true,\n"
            "      .EXT_image_drm_format_modifier = true,\n"
            "      .EXT_image_robustness = true,\n"
            "      .EXT_image_sliced_view_of_3d = true,\n"
            "      .EXT_image_view_min_lod = true,",
            "enable VK_EXT_image_sliced_view_of_3d device extension in tu_device.cc",
        )
        replace_once(
            tu_dev_cc,
            "   /* VK_EXT_image_2d_view_of_3d  */\n"
            "   features->image2DViewOf3D = true;\n"
            "   features->sampler2DViewOf3D = true;\n",
            "   /* VK_EXT_image_2d_view_of_3d  */\n"
            "   features->image2DViewOf3D = true;\n"
            "   features->sampler2DViewOf3D = true;\n\n"
            "   /* VK_EXT_image_sliced_view_of_3d */\n"
            "   features->imageSlicedViewOf3D = true;\n",
            "enable imageSlicedViewOf3D feature in tu_device.cc",
        )
    if tu_img_cc.is_file():
        replace_once(
            tu_img_cc,
            "   case VK_IMAGE_VIEW_TYPE_3D:\n"
            "      args.type = FDL_VIEW_TYPE_3D;\n"
            "      break;",
            "   case VK_IMAGE_VIEW_TYPE_3D:\n"
            "      args.storage_z_slice_offset = iview->vk.storage.z_slice_offset;\n"
            "      args.storage_z_slice_count = iview->vk.storage.z_slice_count;\n"
            "      args.type = FDL_VIEW_TYPE_3D;\n"
            "      break;",
            "wire storage z_slice_offset/count for 3D views in tu_image.cc",
        )

    print("ALL Turnip Vulkan 1.3 (MSM + Zero-Copy DXGI WSI + Hardware Sparse Residency + A7xx Conservative Rast) & Freedreno OpenGL 4.6 (Zero-Copy DXGI WGL) + Win32 Shader Cache + ARM64X patches applied cleanly!")


if __name__ == "__main__":
    main()
