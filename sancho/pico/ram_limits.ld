/* SPDX-License-Identifier: GPL-2.0-or-later */
PICO_HEAP_MIN_BYTES = 126512;
sc_pico_core1_stack = ORIGIN(SCRATCH_X);
ASSERT(__HeapLimit - __end__ >= PICO_HEAP_MIN_BYTES,
       "the heap is under PICO_HEAP_MIN_BYTES: free static RAM, the minimum never falls")
ASSERT(__scratch_x_start__ == __scratch_x_end__ && __scratch_y_start__ == __scratch_y_end__,
       "data is linked into the scratch banks, where core 1's stack lies")
ASSERT(__StackTop - sc_pico_core1_stack == 8192,
       "core 1's stack is both scratch banks")
