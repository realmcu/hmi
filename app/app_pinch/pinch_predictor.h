#ifndef PINCH_PREDICTOR_H
#define PINCH_PREDICTOR_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* TFLM predictor for the apple_cnn_lite double-pinch model.
 * Input: int8 [1, 100, 7] = 700 bytes; output: int8 [1]. */
int pinch_predictor_init(void);
int pinch_predictor_invoke(void);
int pinch_predictor_run(const int8_t *input_700);

size_t pinch_predictor_arena_used(void);
int8_t pinch_predictor_output(void);
int pinch_predictor_probe(void);

#ifdef __cplusplus
}
#endif

#endif /* PINCH_PREDICTOR_H */
