/* The functions TensorFlow Lite's Hexagon delegate calls, on the NPU's "hexagon_nn" program. */
#include <stdbool.h>
#include "hexagon_nn_domains_stub.c"
#include "tensorflow/lite/delegates/hexagon/hexagon_nn/hexagon_nn_init.h"

static remote_handle64 nn;
#define NN(name, ...) return nn ? hexagon_nn_domains_##name(nn, ##__VA_ARGS__) : -1

void hexagon_nn_global_init(void)
{
    if (!nn && hexagon_nn_domains_open("file:///libhexagon_nn_skel.so?hexagon_nn_domains_skel_handle_invoke&_modver=1.0", &nn))
        nn = 0;
}
void hexagon_nn_global_teardown(void)
{
    if (nn)
        hexagon_nn_domains_close(nn), nn = 0;
}
bool hexagon_nn_is_device_supported(void)
{
    hexagon_nn_global_init();
    return nn != 0;
}
int hexagon_nn_version(int *v) { NN(version, v); }
int hexagon_nn_hexagon_interface_version(void) /* the program's own: it is newer than these call definitions */
{
    int v = -1;
    hexagon_nn_version(&v);
    return v;
}
int hexagon_nn_config(void) { return nn ? hexagon_nn_domains_config(nn) : -1; }
int hexagon_nn_init(hexagon_nn_nn_id *g) { NN(init, g); }
int hexagon_nn_set_powersave_level(unsigned int level) { NN(set_powersave_level, level); }
int hexagon_nn_set_debug_level(hexagon_nn_nn_id id, int level) { NN(set_debug_level, id, level); }
int hexagon_nn_prepare(hexagon_nn_nn_id id) { NN(prepare, id); }
int hexagon_nn_append_node(hexagon_nn_nn_id id, unsigned int node_id, unsigned int operation, hexagon_nn_padding_type padding,
                           const hexagon_nn_input *in, int n_in, const hexagon_nn_output *out, int n_out)
{
    NN(append_node, id, node_id, operation, padding, in, n_in, out, n_out);
}
int hexagon_nn_append_const_node(hexagon_nn_nn_id id, unsigned int node_id, unsigned int batches, unsigned int height,
                                 unsigned int width, unsigned int depth, const unsigned char *data, int len)
{
    NN(append_const_node, id, node_id, batches, height, width, depth, data, len);
}
int hexagon_nn_execute(hexagon_nn_nn_id id, unsigned int b, unsigned int h, unsigned int w, unsigned int d,
                       const unsigned char *in, int in_len, unsigned int *bo, unsigned int *ho, unsigned int *wo,
                       unsigned int *dout, unsigned char *out, int out_len, unsigned int *got)
{
    NN(execute, id, b, h, w, d, in, in_len, bo, ho, wo, dout, out, out_len, got);
}
int hexagon_nn_execute_new(hexagon_nn_nn_id id, const hexagon_nn_tensordef *in, int n_in, hexagon_nn_tensordef *out, int n_out)
{
    NN(execute_new, id, in, n_in, out, n_out);
}
int hexagon_nn_teardown(hexagon_nn_nn_id id) { NN(teardown, id); }
int hexagon_nn_snpprint(hexagon_nn_nn_id id, unsigned char *buf, int len) { NN(snpprint, id, buf, len); }
int hexagon_nn_getlog(hexagon_nn_nn_id id, unsigned char *buf, int len) { NN(getlog, id, buf, len); }
int hexagon_nn_get_perfinfo(hexagon_nn_nn_id id, hexagon_nn_perfinfo *info, int len, unsigned int *n)
{
    NN(get_perfinfo, id, info, len, n);
}
int hexagon_nn_reset_perfinfo(hexagon_nn_nn_id id, unsigned int event) { NN(reset_perfinfo, id, event); }
int hexagon_nn_op_id_to_name(unsigned int node_id, char *name, int len) { NN(op_id_to_name, node_id, name, len); }
