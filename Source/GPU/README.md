# Adreno650-WoA

Open-source Windows 11 ARM64 WDDM 2.7 Display + 3D GPU driver stack for **Qualcomm Adreno 650 (SM8250 / Kona)**, targeting **Xiaomi Mi 10 (`umi`)**.

Ported from [SharkyWoA](https://github.com/SharkyWoA)'s open-source Adreno 740 Windows on ARM stack (`Adreno740-KMD`, `Adreno740-UMD-Mesa`, `Adreno740-D3D11-DXVK`, `SM8550Kit`).

## Components
- `kmd/` — WDDM 2.7 kernel-mode display & 3D driver (`Adreno650.sys`)
- `umd-mesa/` — Mesa Turnip Vulkan 1.4 ICD + Zink/Freedreno OpenGL WGL ICD + WDDM transport overlay
- `d3d11-dxvk/` — DXVK-based WDDM Direct3D 11 UMD (`adreno650_d3d11umd.dll`)
- `tools/` — Cross-compilation build scripts for Linux/macOS (`clang` + `lld-link` + WDK ARM64)

## License
GNU Affero General Public License v3.0 or later (`AGPL-3.0-or-later`). See [LICENSE](LICENSE).
