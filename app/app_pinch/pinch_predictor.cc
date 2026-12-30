/* TFLite Micro runner for the apple_cnn_lite double-pinch model.
 *
 * The model flatbuffer lives in XIP flash (section .rodata.pinch_model).
 * Only the operators used by the model are registered so --gc-sections drops
 * the rest of TFLM.  The RTL8762D bare-metal startup does not run C++ global
 * constructors, so the resolver and interpreter are placement-new'd here. */
#include "pinch_predictor.h"

#include <cstddef>
#include <cstdint>
#include <new>

/* Bare metal has no abort()/_exit(): the flatbuffers asserts are diagnostics
 * only, malformed buffers are reported via the verifier's return value. */
#define FLATBUFFERS_ASSERT(cond) ((void)0)
#include "flatbuffers/verifier.h"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/micro/schema/schema_generated.h"

#ifndef PINCH_ARENA_BYTES
#define PINCH_ARENA_BYTES (41984u)
#endif

#define PINCH_INPUT_BYTES (100u * 7u)

extern "C" {
extern const uint8_t _binary_pinch_model_tflite_start[];
extern const uint8_t _binary_pinch_model_tflite_end[];
}

namespace {

using PinchOpResolver = tflite::MicroMutableOpResolver<12>;

alignas(16) uint8_t g_tensor_arena[PINCH_ARENA_BYTES];
alignas(8) uint8_t g_interpreter_storage[sizeof(tflite::MicroInterpreter)];
alignas(8) uint8_t g_resolver_storage[sizeof(PinchOpResolver)];
PinchOpResolver *g_resolver = nullptr;
tflite::MicroInterpreter *g_interpreter = nullptr;
int g_init_rc = 0;

bool register_ops() {
    if (g_resolver == nullptr) {
        g_resolver = new (g_resolver_storage) PinchOpResolver();
    }
    return g_resolver->AddReshape() == kTfLiteOk &&
           g_resolver->AddLogistic() == kTfLiteOk &&
           g_resolver->AddMul() == kTfLiteOk &&
           g_resolver->AddAdd() == kTfLiteOk &&
           g_resolver->AddConv2D() == kTfLiteOk &&
           g_resolver->AddDepthwiseConv2D() == kTfLiteOk &&
           g_resolver->AddFullyConnected() == kTfLiteOk &&
           g_resolver->AddTranspose() == kTfLiteOk &&
           g_resolver->AddConcatenation() == kTfLiteOk &&
           g_resolver->AddSplit() == kTfLiteOk &&
           g_resolver->AddMaxPool2D() == kTfLiteOk &&
           g_resolver->AddGather() == kTfLiteOk;
}

}  // namespace

extern "C" int pinch_predictor_init(void) {
    if (g_interpreter != nullptr || g_init_rc != 0) {
        return g_init_rc;
    }
    const uint8_t *model_data = _binary_pinch_model_tflite_start;
    const size_t model_size = static_cast<size_t>(
        _binary_pinch_model_tflite_end - _binary_pinch_model_tflite_start);
    /* USER_DATA2 is not part of the APP image, so on a device whose user data
     * was never written the model area is erased flash (0xFF).  Verify the
     * buffer before GetModel() dereferences the root offset: an erased model
     * would otherwise resolve to a bogus table pointer and fault at boot. */
    flatbuffers::Verifier verifier(model_data, model_size);
    if (!tflite::VerifyModelBuffer(verifier)) {
        g_init_rc = -1;
        return g_init_rc;
    }
    const tflite::Model *model = tflite::GetModel(model_data);
    if (model == nullptr || model->version() != TFLITE_SCHEMA_VERSION) {
        g_init_rc = -1;
        return g_init_rc;
    }
    if (!register_ops()) {
        g_init_rc = -2;
        return g_init_rc;
    }
    g_interpreter = new (g_interpreter_storage) tflite::MicroInterpreter(
        model, *g_resolver, g_tensor_arena, sizeof(g_tensor_arena));
    if (g_interpreter->AllocateTensors() != kTfLiteOk) {
        g_interpreter->~MicroInterpreter();
        g_interpreter = nullptr;
        g_init_rc = -3;
    }
    return g_init_rc;
}

extern "C" int pinch_predictor_invoke(void) {
    if (g_interpreter == nullptr) {
        return -4;
    }
    return g_interpreter->Invoke() == kTfLiteOk ? 0 : -4;
}

extern "C" int pinch_predictor_run(const int8_t *input_700) {
    int rc = pinch_predictor_init();
    if (rc != 0) {
        return rc;
    }
    int8_t *dst = static_cast<int8_t *>(g_interpreter->input(0)->data.data);
    if (dst == nullptr || input_700 == nullptr) {
        return -5;
    }
    for (size_t i = 0; i < PINCH_INPUT_BYTES; ++i) {
        dst[i] = input_700[i];
    }
    return pinch_predictor_invoke();
}

extern "C" size_t pinch_predictor_arena_used(void) {
    return g_interpreter != nullptr ? g_interpreter->arena_used_bytes() : 0u;
}

extern "C" int8_t pinch_predictor_output(void) {
    if (g_interpreter == nullptr) {
        return 0;
    }
    const int8_t *out =
        static_cast<const int8_t *>(g_interpreter->output(0)->data.data);
    return out != nullptr ? out[0] : 0;
}

extern "C" int pinch_predictor_probe(void) {
    int rc = pinch_predictor_init();
    if (rc != 0) {
        return rc;
    }
    static const int8_t zeros[PINCH_INPUT_BYTES] = {0};
    return pinch_predictor_run(zeros);
}
