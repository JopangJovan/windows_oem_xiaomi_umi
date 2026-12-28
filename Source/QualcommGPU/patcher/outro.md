
Meaning of the new settings: use the extension file, memory layout for this phone's RAM, 1152 KB tile memory, no tiled desktop surface, no ACD, no compressed surfaces. The two hardware lines make Windows match this driver to the GPU that our UEFI describes.

## Known limits of revision @@REV@@

- The D3D11 driver is patched for ARM64 and x64 programs. The files for 32-bit programs are still the Adreno 690 versions.
- Direct3D 12 is on again since revision 5588 (ARM64 and x64 programs, feature level 12_1). Tested: own test programs in all drawing modes Minecraft Bedrock (menu 90 fps on 5614; a world with Vibrant Visuals was last tested on an older revision) and Minecraft Java 26.4.1 through Mesa Dozen (Vulkan). Not tested: other games, tiled resources.
- New in 5614 (Direct3D 12 only): passes with few or small draws are drawn directly even if they blend, and depth buffers created as R32_FLOAT are compressed. Minecraft Java at the same place: 70 -> 78 fps without a limit, GPU load 65-72 % -> 49 % at 60 fps.
- 24-bit depth buffers (D24S8) are not compressed, which costs some memory bandwidth. Reason: see the D24S8 patches.
- Hardware video decoding: H.264 is tested from 360p to 4096x2160 through Direct3D 11 (Edge), and 1080p and 4K through Direct3D 12, where all 17 pictures of the test were byte-identical to a software decoder. Not tested: 8K, interlaced video, other programs that decode through Direct3D 12. Edge's own Direct3D 12 decoder is off by default; when forced on, it refused at 1080p and used the CPU. H.265 is not offered: the first picture is right, later ones are partly green. VP9 and VP8 run on the CPU, because the signed video firmware of this phone cannot decode them for Windows. The Adreno 650 has no AV1 decoder.
- Hardware video encoding: not offered (the INF removes both Qualcomm encoders). The video firmware crashes when an encoder starts, and Windows then stops with blue screen 0x10E. Edge encodes H.264 on the CPU instead (tested).
- System cache (LLCC): the driver uses slices 11 and 12. `qcsyscache` must switch them on before the GPU starts.
- The GPU always runs at 587 MHz. Speed changes are turned off, so it uses more power than it should.
- A GPU hang still ends in a blue screen, because the reset does not work yet.
