// npubench model.tflite labels.txt: runs a quantized image model on the processor and on the NPU, compares and times both.
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <memory>
#include <string>
#include <vector>
#include "tensorflow/lite/delegates/hexagon/hexagon_delegate.h"
#include "tensorflow/lite/interpreter.h"
#include "tensorflow/lite/kernels/register.h"
#include "tensorflow/lite/model.h"

static bool run(tflite::Interpreter& it, int pictures, std::vector<std::vector<uint8_t>>& results, double* ms) {
  uint8_t* in = it.typed_input_tensor<uint8_t>(0);
  size_t n_in = it.input_tensor(0)->bytes, n_out = it.output_tensor(0)->bytes;
  double total = 0;
  for (int p = -1; p < pictures; p++) {  // the first run is not counted
    uint32_t seed = 12345u + (p < 0 ? 0 : p) * 7919u;
    for (size_t i = 0; i < n_in; i++) {  // made-up pictures: blocks of colour
      size_t y = i / 3 / 224, x = i / 3 % 224;
      uint32_t h = (seed + (x / 32) * 31u + (y / 32) * 997u + i % 3 * 131u) * 2654435761u;
      in[i] = h >> 24;
    }
    auto t = std::chrono::steady_clock::now();
    if (it.Invoke() != kTfLiteOk) return false;
    if (p < 0) continue;
    total += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
    const uint8_t* out = it.typed_output_tensor<uint8_t>(0);
    results.emplace_back(out, out + n_out);
  }
  *ms = total / pictures;
  return true;
}

static LONG WINAPI crashed(EXCEPTION_POINTERS* e) {
  auto base = (char*)GetModuleHandleW(nullptr);
  std::printf("crash %08lx at +0x%llx, address %p\n", e->ExceptionRecord->ExceptionCode,
              (unsigned long long)((char*)e->ExceptionRecord->ExceptionAddress - base),
              (void*)e->ExceptionRecord->ExceptionInformation[1]);
  return EXCEPTION_EXECUTE_HANDLER;
}

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  SetUnhandledExceptionFilter(crashed);
  if (argc < 2) return std::printf("npubench model.tflite [labels.txt]\n"), 2;
  auto model = tflite::FlatBufferModel::BuildFromFile(argv[1]);
  if (!model) return 1;
  std::vector<std::string> labels;
  if (argc > 2) {
    std::ifstream f(argv[2]);
    for (std::string l; std::getline(f, l);) labels.push_back(l);
  }
  tflite::ops::builtin::BuiltinOpResolverWithoutDefaultDelegates ops;
  std::vector<std::vector<uint8_t>> cpu, npu;
  double cpu_ms = 0, npu_ms = 0;
  const int pictures = 20;
  for (int threads : {1, 4}) {
    std::unique_ptr<tflite::Interpreter> it;
    tflite::InterpreterBuilder(*model, ops)(&it, threads);
    if (!it || it->AllocateTensors() != kTfLiteOk) return 1;
    cpu.clear();
    if (!run(*it, pictures, cpu, &cpu_ms)) return 1;
    std::printf("processor, %d thread(s): %.1f ms per picture\n", threads, cpu_ms);
  }
  TfLiteHexagonInit();
  TfLiteHexagonDelegateOptions options = {};
  TfLiteDelegate* delegate = TfLiteHexagonDelegateCreate(&options);
  if (!delegate) return std::printf("NPU not available\n"), 1;
  {
    std::unique_ptr<tflite::Interpreter> it;
    tflite::InterpreterBuilder(*model, ops)(&it);
    if (!it || it->ModifyGraphWithDelegate(delegate) != kTfLiteOk || it->AllocateTensors() != kTfLiteOk)
      return std::printf("the NPU did not take the model\n"), 1;
    std::printf("steps of the model: %zu, after handing over to the NPU: %zu\n", it->nodes_size(), it->execution_plan().size());
    if (!run(*it, pictures, npu, &npu_ms)) return std::printf("running on the NPU failed\n"), 1;
    std::printf("NPU: %.1f ms per picture\n", npu_ms);
  }
  int same = 0, worst = 0;
  for (int p = 0; p < pictures; p++) {
    size_t a = (std::max_element)(cpu[p].begin(), cpu[p].end()) - cpu[p].begin();
    size_t b = (std::max_element)(npu[p].begin(), npu[p].end()) - npu[p].begin();
    same += a == b;
    for (size_t i = 0; i < cpu[p].size(); i++) worst = (std::max)(worst, std::abs(cpu[p][i] - npu[p][i]));
    if (p < 3 && a < labels.size() && b < labels.size())
      std::printf("picture %d: processor says '%s', NPU says '%s'\n", p, labels[a].c_str(), labels[b].c_str());
  }
  std::printf("same first answer: %d of %d; largest difference of a score: %d of 255\n", same, pictures, worst);
  TfLiteHexagonDelegateDelete(delegate);
  TfLiteHexagonTearDown();
  return 0;
}
