/*
 * Static-AOT model constants.
 *
 * The AIModel package emits neutral section names and lets the SoC project
 * choose the region. They are read-only and referenced only indirectly through
 * the generated descriptor tables, so KEEP() is required: without it the
 * linker may drop the tables and inference would silently read wrong data.
 *
 * This snippet is included from Zephyr's .rodata output section, which lives
 * in the ROMABLE region (Flash).
 */
KEEP(*(.aimodel.weights))
KEEP(*(.aimodel.persistent))
