#pragma once
#include <stdint.h>
typedef struct { int32_t n, h, w, c; } aimodel_aot_shape4_t;
typedef struct {
    int32_t stride_h, stride_w, pad_h, pad_w;
    int32_t input_offset, output_offset, activation_min, activation_max;
    const int32_t *multipliers; const int32_t *shifts;
} aimodel_aot_conv_params_t;
typedef struct {
    int32_t stride_h, stride_w, pad_h, pad_w, depth_multiplier;
    int32_t input_offset, output_offset, activation_min, activation_max;
    const int32_t *multipliers; const int32_t *shifts;
} aimodel_aot_depthwise_params_t;
typedef struct {
    int32_t stride_h, stride_w, filter_h, filter_w, pad_h, pad_w;
    int32_t activation_min, activation_max;
} aimodel_aot_pool_params_t;
typedef struct {
    int32_t input_offset, filter_offset, output_offset, activation_min, activation_max;
    const int32_t *multipliers; const int32_t *shifts; int32_t per_channel;
} aimodel_aot_fc_params_t;
int aimodel_aot_kernel_reshape(const int8_t *input, int8_t *output, uint32_t bytes);
int aimodel_aot_kernel_conv_2d(const aimodel_aot_conv_params_t *params,
    aimodel_aot_shape4_t input_shape, const int8_t *input,
    aimodel_aot_shape4_t filter_shape, const int8_t *filter, const int32_t *bias,
    aimodel_aot_shape4_t output_shape, void *scratch, int32_t scratch_bytes, int8_t *output);
int aimodel_aot_kernel_conv_2d_scratch_size(const aimodel_aot_conv_params_t *params,
    aimodel_aot_shape4_t input_shape, aimodel_aot_shape4_t filter_shape,
    aimodel_aot_shape4_t output_shape);
int aimodel_aot_kernel_depthwise_conv_2d(const aimodel_aot_depthwise_params_t *params,
    aimodel_aot_shape4_t input_shape, const int8_t *input,
    aimodel_aot_shape4_t filter_shape, const int8_t *filter, const int32_t *bias,
    aimodel_aot_shape4_t output_shape, void *scratch, int32_t scratch_bytes, int8_t *output);
int aimodel_aot_kernel_depthwise_conv_2d_scratch_size(const aimodel_aot_depthwise_params_t *params,
    aimodel_aot_shape4_t input_shape, aimodel_aot_shape4_t filter_shape,
    aimodel_aot_shape4_t output_shape);
int aimodel_aot_kernel_max_pool_2d(const aimodel_aot_pool_params_t *params,
    aimodel_aot_shape4_t input_shape, const int8_t *input,
    aimodel_aot_shape4_t output_shape, int8_t *output);
int aimodel_aot_kernel_fully_connected(const aimodel_aot_fc_params_t *params,
    int32_t batches, int32_t input_depth, const int8_t *input,
    int32_t output_depth, const int8_t *filter, const int32_t *bias,
    const int32_t *kernel_sum, int8_t *output);
int aimodel_aot_kernel_fully_connected_scratch_size(int32_t input_depth, int32_t output_depth);
int aimodel_aot_kernel_softmax(const int8_t *input, int32_t outer_size, int32_t depth,
    int32_t input_multiplier, int32_t input_left_shift, int32_t diff_min, int8_t *output);
int aimodel_aot_kernel_concatenation(const int8_t *const *inputs, const int32_t *axis_sizes,
    int32_t input_count, int32_t outer_size, int32_t inner_size, int8_t *output);
int aimodel_aot_kernel_strided_slice(const int8_t *input, int8_t *output, int32_t rank,
    const int32_t *input_shape, const int32_t *output_shape,
    const int32_t *starts, const int32_t *strides);
int aimodel_aot_kernel_split_v(const int8_t *input, int8_t *const *outputs,
    const int32_t *sizes, int32_t output_count, int32_t outer_size, int32_t inner_size);
int aimodel_aot_kernel_logistic(const int8_t *input, int8_t *output,
    uint32_t elements, const int8_t lookup_table[256]);
int aimodel_aot_kernel_quantize(const void *input, void *output, uint32_t elements,
    int32_t input_zero_point, int32_t output_zero_point, int32_t multiplier,
    int32_t shift, int32_t input_unsigned, int32_t output_unsigned);
