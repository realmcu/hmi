/*
 * aimodel_placement.h - shipped with an AIModel Tool deployment package.
 *
 * The tool emits its own neutral section names. It never decides whether the
 * model or the weights live in Flash, SRAM, TCM or external memory: the SoC
 * project's linker script / scatter file selects the physical region, and the
 * startup code copies the load image when the run address differs from it.
 *
 * Override a section name, or a whole attribute macro, from your build system.
 * The reliable way is a private header included before this one:
 *
 *     #define AIMODEL_SECTION_WEIGHTS ".app.ram.data"
 *
 * A command-line override needs shell-specific quoting and differs between
 * GCC and armclang; prefer the header.
 *
 * Do NOT define an AIMODEL_SECTION_* macro as empty. section() takes exactly
 * one string argument, so an empty value fails to compile with
 * "wrong number of arguments specified for 'section' attribute".
 * To drop the section attribute entirely, override AIMODEL_*_ATTR instead.
 *
 * Changing this header only affects source rebuilt in your project. An already
 * compiled .a/.lib keeps the section names it was built with; select those with
 * the linker script instead.
 */
#ifndef AIMODEL_PLACEMENT_H
#define AIMODEL_PLACEMENT_H

/* Interpreter: the complete TFLite FlatBuffer. */
#ifndef AIMODEL_SECTION_MODEL
#define AIMODEL_SECTION_MODEL ".aimodel.model"
#endif

/* AOT: weights, bias, quantization parameters, lookup tables, descriptor tables. */
#ifndef AIMODEL_SECTION_WEIGHTS
#define AIMODEL_SECTION_WEIGHTS ".aimodel.weights"
#endif

/* AOT: initial values of resource variables, copied into the Arena by init(). */
#ifndef AIMODEL_SECTION_PERSISTENT
#define AIMODEL_SECTION_PERSISTENT ".aimodel.persistent"
#endif

/*
 * 16-byte alignment is a runtime requirement (vector loads on MVE targets) and
 * must survive any override of the attribute macros below.
 */
#if defined(__GNUC__) || defined(__clang__) || defined(__ARMCC_VERSION)
#define AIMODEL_PLACEMENT_SUPPORTED 1
#define AIMODEL_SECTION_ATTR(NAME) __attribute__((aligned(16), section(NAME)))
#else
/* MSVC and other toolchains reject GNU section attributes. The objects stay in
 * their default read-only section; only the linker can place them. */
#define AIMODEL_PLACEMENT_SUPPORTED 0
#define AIMODEL_SECTION_ATTR(NAME)
#endif

#ifndef AIMODEL_MODEL_ATTR
#define AIMODEL_MODEL_ATTR AIMODEL_SECTION_ATTR(AIMODEL_SECTION_MODEL)
#endif

#ifndef AIMODEL_WEIGHTS_ATTR
#define AIMODEL_WEIGHTS_ATTR AIMODEL_SECTION_ATTR(AIMODEL_SECTION_WEIGHTS)
#endif

#ifndef AIMODEL_PERSISTENT_ATTR
#define AIMODEL_PERSISTENT_ATTR AIMODEL_SECTION_ATTR(AIMODEL_SECTION_PERSISTENT)
#endif

#endif /* AIMODEL_PLACEMENT_H */
