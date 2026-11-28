/* SPDX-License-Identifier: GPL-2.0-or-later */
/* tests/test_gpu.py's wasm: the page's GPU noise reduction (quixote/
 * engine/qx_gpu.c, its qx_gpu import answered by gpu.js) next to libft's
 * C (ft_nr.c, built with its functions renamed *_on_cpu, as the page's
 * build renames them away). */
#include <stdlib.h>

void* ref_alloc(size_t length_bytes) { return malloc(length_bytes); }
