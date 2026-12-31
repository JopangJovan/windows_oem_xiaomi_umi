// Replaces the delegate's hexagon_implementation.cc: the functions are linked in, not looked up in an Android library.
#include "tensorflow/lite/delegates/hexagon/hexagon_implementation.h"
#include "tensorflow/lite/delegates/hexagon/hexagon_nn/hexagon_nn_init.h"

namespace tflite {
const HexagonNN* HexagonNNImplementation() {
  static HexagonNN nn = [] {
    HexagonNN n;
#define F(name) n.name = ::name
    F(hexagon_nn_config); F(hexagon_nn_init); F(hexagon_nn_set_powersave_level); F(hexagon_nn_set_debug_level);
    F(hexagon_nn_prepare); F(hexagon_nn_append_node); F(hexagon_nn_append_const_node); F(hexagon_nn_execute);
    F(hexagon_nn_execute_new); F(hexagon_nn_teardown); F(hexagon_nn_snpprint); F(hexagon_nn_getlog);
    F(hexagon_nn_get_perfinfo); F(hexagon_nn_reset_perfinfo); F(hexagon_nn_op_id_to_name);
    F(hexagon_nn_global_teardown); F(hexagon_nn_global_init); F(hexagon_nn_is_device_supported); F(hexagon_nn_version);
    F(hexagon_nn_hexagon_interface_version);
    n.interface_loaded = true;
    return n;
  }();
  return &nn;
}
}  // namespace tflite
