
Meaning of the new settings: use the extension file, memory layout for this phone's RAM, 1152 KB tile memory, no tiled desktop surface, no ACD, no compressed surfaces. The two hardware lines make Windows match this driver to the GPU that our UEFI describes.

## Known limits of revision @@REV@@

- Direct3D 11 is patched for ARM64, x64, 32-bit ARM and x86 programs (32-bit since revision 5621). Tested: 27 drawing features per type and an Aquarium-like scene, pictures identical to the ARM64 driver. 32-bit programs have no Direct3D 12: those files are still the Adreno 690 versions and are not offered to Windows.
- Direct3D 12 is on again since revision 5588 (ARM64 and x64 programs, feature level 12_1). Tested: own test programs in all drawing modes Minecraft Bedrock (menu 90 fps on 5614; a world with Vibrant Visuals was last tested on an older revision) and Minecraft Java 26.4.1 through Mesa Dozen (Vulkan). Not tested: other games, tiled resources.
- New in 5614 (Direct3D 12 only): passes with few or small draws are drawn directly even if they blend, and depth buffers created as R32_FLOAT are compressed. Minecraft Java at the same place: 70 -> 78 fps without a limit, GPU load 65-72 % -> 49 % at 60 fps.
- 24-bit depth buffers (D24S8) are not compressed, which costs some memory bandwidth. Reason: see the D24S8 patches.
- Hardware video decoding: H.264 is tested from 360p to 4096x2160 through Direct3D 11 (Edge), and 1080p and 4K through Direct3D 12, where all 17 pictures of the test were byte-identical to a software decoder. Not tested: 8K, interlaced video, other programs that decode through Direct3D 12. Edge's own Direct3D 12 decoder is off by default; when forced on, it refused at 1080p and used the CPU. H.265 is not offered: the first picture is right, later ones are partly green. VP9 and VP8 run on the CPU, because the signed video firmware of this phone cannot decode them for Windows. The Adreno 650 has no AV1 decoder.
- Hardware video encoding: not offered (the INF removes both Qualcomm encoders). The video firmware crashes when an encoder starts, and Windows then stops with blue screen 0x10E. Edge encodes H.264 on the CPU instead (tested).
- System cache (LLCC): the driver uses slices 11 and 12. `qcsyscache` must switch them on before the GPU starts.
- GPU speed (since 5624): our code measures how busy the GPU is and asks Qualcomm's function at 0x358D08 for a step between 305 and 587 MHz. The GPU voltage stays at the level of the top step, so this saves less power than it could.
- A GPU hang no longer ends in a blue screen (since 5620): the GPU restarts and the desktop stays. Tested with 12 provoked and real hangs, all recovered. The program that caused it loses its picture.
