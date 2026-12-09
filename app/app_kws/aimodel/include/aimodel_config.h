#pragma once
#include <stdint.h>
#include "aimodel_placement.h"
#if defined(__GNUC__) || defined(__clang__)
#define AIMODEL_ALIGN(N) __attribute__((aligned(N)))
#elif defined(_MSC_VER)
#define AIMODEL_ALIGN(N) __declspec(align(N))
#else
#define AIMODEL_ALIGN(N)
#endif
/* Constants always carry the tool's neutral section name. The SoC project
 * decides the physical location in its linker script; this generator never
 * selects Flash or SRAM. */
#define AIMODEL_AOT_CONST AIMODEL_WEIGHTS_ATTR
#define AIMODEL_AOT_PERSISTENT AIMODEL_PERSISTENT_ATTR
#define AIMODEL_EXECUTION_RUNTIME_STATIC_AOT 1
#define AIMODEL_REQUIRED_ARENA_BYTES 21744U
#define AIMODEL_ARENA_ALIGNMENT 16U
#define AIMODEL_TENSOR_COUNT 94U
#define AIMODEL_NODE_COUNT 53U
#define AIMODEL_SCRATCH_OFFSET 5824U
#define AIMODEL_SCRATCH_BYTES 11408U
#define AIMODEL_PERSISTENT_OFFSET 17232U
#define AIMODEL_PERSISTENT_BYTES 4512U
#define AIMODEL_FC_KERNEL_SUM_CACHE_BYTES 16U
#define AIMODEL_VARIABLE_COUNT 6U
#define AIMODEL_AOT_HAS_CONV_2D 1
#define AIMODEL_AOT_HAS_DEPTHWISE_CONV_2D 1
#define AIMODEL_AOT_HAS_MAX_POOL_2D 0
#define AIMODEL_AOT_HAS_FULLY_CONNECTED 1
#define AIMODEL_AOT_HAS_SOFTMAX 0
