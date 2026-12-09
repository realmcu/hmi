#ifndef AIMODEL_API_H
#define AIMODEL_API_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef enum {
    AIMODEL_OK = 0,
    AIMODEL_ERROR_INVALID_ARGUMENT = 1,
    AIMODEL_ERROR_ARENA_TOO_SMALL = 2,
    AIMODEL_ERROR_MODEL_INIT = 3,
    AIMODEL_ERROR_UNSUPPORTED_OPERATOR = 4,
    AIMODEL_ERROR_ETHOSU_INIT = 5,
    AIMODEL_ERROR_ETHOSU_INVOKE = 6,
    AIMODEL_ERROR_INVOKE = 7
} aimodel_status_t;
typedef enum {
    AIMODEL_DTYPE_UNKNOWN = 0,
    AIMODEL_DTYPE_INT8 = 1,
    AIMODEL_DTYPE_UINT8 = 2,
    AIMODEL_DTYPE_INT16 = 3,
    AIMODEL_DTYPE_INT32 = 4,
    AIMODEL_DTYPE_INT64 = 5,
    AIMODEL_DTYPE_FLOAT32 = 6
} aimodel_dtype_t;
#define AIMODEL_MAX_RANK 8
typedef struct {
    void *data; size_t bytes; aimodel_dtype_t dtype;
    int32_t dims[AIMODEL_MAX_RANK]; uint32_t rank; float scale; int32_t zero_point;
} aimodel_tensor_t;
typedef struct aimodel_context aimodel_context_t;
typedef struct { void *arena; size_t arena_bytes; } aimodel_config_t;
size_t aimodel_context_size(void);
size_t aimodel_required_arena_size(void);
size_t aimodel_required_arena_alignment(void);
aimodel_status_t aimodel_init(void *context_memory, size_t context_bytes,
                              const aimodel_config_t *config, aimodel_context_t **context);
size_t aimodel_input_count(const aimodel_context_t *context);
size_t aimodel_output_count(const aimodel_context_t *context);
aimodel_status_t aimodel_get_input(aimodel_context_t *context, size_t index, aimodel_tensor_t *tensor);
aimodel_status_t aimodel_get_output(aimodel_context_t *context, size_t index, aimodel_tensor_t *tensor);
aimodel_status_t aimodel_invoke(aimodel_context_t *context);
size_t aimodel_arena_used_bytes(const aimodel_context_t *context);
const char *aimodel_status_string(aimodel_status_t status);
int aimodel_runtime_init_detail(void);
int aimodel_failed_operator(void);
int aimodel_variable_count(void);
#ifdef __cplusplus
}
#endif
#endif
