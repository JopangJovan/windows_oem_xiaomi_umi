# TensorFlow Lite on the NPU (test program)

`npubench model.tflite labels.txt` runs a quantized image model on the processor and on the NPU and compares both.
MobileNet v1 224 quantized on the Mi 10: 2.3 to 3.5 ms per picture on the NPU, 6.5 to 14 ms on 4 processor threads.

Needed, not part of this repository:

- TensorFlow 2.17.0 source, and `hexagon_nn_headers_v1.20.0.9.tgz` (the address is in its `third_party/hexagon/workspace.bzl`)
- llvm-mingw (built with 20261215), target `aarch64-w64-mingw32`
- `libhexagon_nn_skel.so` from the phone's Android (`/vendor/lib/rfsa/adsp`), copied next to the NPU driver's other files
  (`C:\Windows\System32\drivers\qcadsprpc8250`) or added to `soc-port/fw/cdsp` before the driver package is built. It is
  Qualcomm's file and is not published here; without it the driver works, but not this program.

Build: `cmake -S . -B build -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=ARM64`
`-DCMAKE_C_COMPILER=aarch64-w64-mingw32-clang -DCMAKE_CXX_COMPILER=aarch64-w64-mingw32-clang++`
`-DCMAKE_BUILD_TYPE=Release -DTF=<tensorflow> -DHEXAGON_HEADERS=<folder>` and `cmake --build build --target npubench`.

Three changes to downloaded code were needed:

- `gemmlowp/contrib/CMakeLists.txt` (in the build folder): remove the MSVC options (`/bigobj /nologo ...`)
- `tensorflow/lite/kernels/elementwise.cc`: replace `std::abs<float>` and `std::abs<int32_t>` by lambdas
- `ruy/ruy/cpuinfo.cc` (in the build folder): `cpuinfo_get_uarch()` returns NULL for this processor under Windows, check it
