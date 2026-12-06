/* SPDX-License-Identifier: GPL-2.0-or-later */
	.globaltype __stack_pointer, i32

	.globl sc_fiber_read_stack_pointer
	.type sc_fiber_read_stack_pointer,@function
sc_fiber_read_stack_pointer:
	.functype sc_fiber_read_stack_pointer () -> (i32)
	global.get __stack_pointer
	end_function

	.globl sc_fiber_write_stack_pointer
	.type sc_fiber_write_stack_pointer,@function
sc_fiber_write_stack_pointer:
	.functype sc_fiber_write_stack_pointer (i32) -> ()
	local.get 0
	global.set __stack_pointer
	end_function
