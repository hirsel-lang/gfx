/* Freestanding string.h for the wasm32 command decoder (web/build_wasm.sh).
 * Clang's own headers have no string.h, and this build uses no libc.
 * With -mbulk-memory these builtins lower to memory.copy and memory.fill, so the
 * module imports no libc symbols. */
#ifndef HGFX_WEB_STRING_H
#define HGFX_WEB_STRING_H
#include <stddef.h>
#define memcpy(d, s, n) __builtin_memcpy((d), (s), (n))
#define memset(d, c, n) __builtin_memset((d), (c), (n))
#endif
