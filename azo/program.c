#define __AZO_PROGRAM_C__

/*
* A languge implementation based on AZ
*
* Copyright (C) Lauris Kaplinski 2016-2018
*/

#include <stdlib.h>
#include <assert.h>

#include <az/extend.h>

#include <azo/bytecode.h>
#include <azo/debugger.h>
#include <azo/parser.h>
#include <azo/keyword.h>
#include <azo/compiler/compiler.h>
#include <azo/compiler/optimizer.h>
#include <azo/compiler/resolver.h>

#include <azo/program.h>

static void azo_program_finalize (AZOProgramClass *klass, AZOProgram *program);

unsigned int
azo_program_get_type()
{
	static unsigned int type = 0;
	unsigned int t = AZ_TYPE_READ(type);
	if (t) return t;
	AZ_TYPES_LOCK();
	if (!type) {
		az_register_type(&type, (const unsigned char *) "AZOProgram", AZ_TYPE_REFERENCE, sizeof (AZOProgramClass), sizeof (AZOProgram),
			AZ_FLAG_FINAL | AZ_FLAG_ZERO_MEMORY, 0, 0,
			NULL,
			NULL,
			(void (*) (const AZImplementation *, void *)) azo_program_finalize);
	}
	t = type;
	AZ_TYPES_UNLOCK();
	return t;
}

static void
azo_program_finalize (AZOProgramClass *klass, AZOProgram *program)
{
	if (program->tcode) free (program->tcode);
	azo_datablock_finalize(&program->shared_data);
}

AZOProgram *
azo_program_new(AZOContext *ctx, AZOFrame *frame, AZONode *tree, AZOSource *src)
{
	AZOProgram *prog = (AZOProgram *) az_instance_new(AZO_TYPE_PROGRAM);
	AZOCode *code = &frame->code;

	prog->ctx = ctx;
	prog->tcode = code->bc;
	prog->tcode_length = code->bc_len;

	prog->signature = frame->signature;
	prog->n_locals = frame->max_n_locals;
	prog->n_captures = frame->n_captures;
	prog->n_static = frame->n_static;
	prog->n_const = code->data_len;
	prog->n_shared = frame->n_shared;

	/* Initialize static datablock: shared variables first, then constants */
	azo_datablock_init(&prog->shared_data, prog->n_shared + prog->n_const);
	/* Write constants to static block after shared region */
	for (unsigned int i = 0; i < code->data_len; i++) {
		azo_datablock_transfer_val(&prog->shared_data, prog->n_shared + i, code->data[i].impl, &code->data[i].v, AZO_DATABLOCK_FLAG_FINAL);
	}
	free (code->data);
	code->data = NULL;
	code->data_size = 0;
	if (code->exprs) {
		azo_debug_info_setup(&prog->debug, code, src);
	}
	/* Clear code */
	code->bc = NULL;
	code->bc_len = 0;
	code->bc_size = 0;
	code->data_len = 0;

	return prog;
}

void
azo_program_print_bytecode (AZOProgram *prog)
{
	unsigned int ic = 0;
	while (ic < prog->tcode_length) {
		uint8_t c[1024];
		azo_bc_print_instruction(c, 1024, prog->tcode, ic, prog->tcode_length);
		fprintf(stdout, "%04d %s\n", ic, c);
		ic = azo_bc_next_instruction(prog->tcode, ic, prog->tcode_length);
	}
}

AZOProgram *
azo_program_compile(AZOContext *globals, AZOSource *src,
	const AZImplementation *this_impl, void *this_inst, unsigned int ret_type,unsigned int n_args, AZString *arg_names[], const unsigned int arg_types[])
{
	AZOParser parser;
	azo_parser_setup (&parser, src);
	AZONode *root = azo_parser_parse (&parser);
	//azo_node_print_info(root, stderr, src, 0);

	AZOCompilerContext comp_ctx = {
		/* Member programs (this_impl without instance): the signature includes 'this' as argument 0 */
		.signature = (this_impl && !this_inst)
			? az_function_signature_new_with_this(0, AZ_IMPL_TYPE (this_impl), ret_type, n_args, arg_types)
			: az_function_signature_new (0, ret_type, n_args, arg_types),
		.exception_mask = AZO_COMPILER_DEFAULT_EXCEPTION_MASK,
		.calc_mode = AZO_CALCULATE_MODE_SATURATE
	};
	AZOCompiler comp;
	azo_compiler_setup(&comp, globals, src);
	comp.debug = 1;

	if (!this_impl) {
		comp_ctx.frame = azo_compiler_new_frame(&comp, NULL, 0, comp_ctx.signature);
		comp_ctx.this_variant = AZO_COMPILER_NO_THIS;
	} else if (!this_inst) {
		comp_ctx.frame = azo_compiler_new_frame(&comp, NULL, 0, comp_ctx.signature);
		/* This is argument 0 */
		AZOVariable *var = azo_frame_declare_this(comp_ctx.frame, AZ_IMPL_TYPE(this_impl));
		comp_ctx.this_variant = AZO_COMPILER_THIS_IS_STACK;
		comp_ctx.this_var_pos = var->pos;
	} else {
		comp_ctx.frame = azo_compiler_new_frame(&comp, NULL, 0, comp_ctx.signature);
		comp_ctx.this_variant = AZO_COMPILER_THIS_IS_SHARED;
		comp_ctx.this_static_pos = azo_frame_append(comp_ctx.frame, this_impl, this_inst);
	}
	for (unsigned int i = 0; i < n_args; i++) {
		if (!azo_frame_declare_variable(comp_ctx.frame, arg_names[i], arg_types[i], 0)) {
			fprintf(stderr, "Variable %s is already defined in current scope\n", arg_names[i]->str);
		}
		// fixme: fail
	}
	int result = azo_compiler_resolve_program(&comp, &comp_ctx, root);
	if (result != 0) {
		azo_parser_release (&parser);
		azo_source_unref(src);
		azo_compiler_release(&comp);
		return NULL;
	}
	//azo_node_print_info(root, stderr, src, 0);
	AZOOptimizer opt;
	azo_optimizer_setup(&opt, &comp);
	result = azo_compiler_optimize_program(&opt, &comp_ctx, root, AZO_OPTIMIZER_FLAG_ALL);
	azo_optimizer_release(&opt);
	if (result != 0) {
		azo_parser_release (&parser);
		azo_source_unref(src);
		azo_compiler_release(&comp);
		return NULL;
	}

	AZOProgram *prog = azo_compiler_compile (&comp, &comp_ctx, root, src);
	azo_parser_release (&parser);
	azo_source_unref(src);
	azo_compiler_release(&comp);
	return prog;
}

AZOProgram *
azo_program_compile_from_text(AZOContext *globals, const uint8_t *name,
	const AZImplementation *this_impl, void *this_inst, unsigned int ret_type, unsigned int n_args, AZString *arg_names[], const unsigned int arg_types[],
	const uint8_t *code, unsigned int code_len)
{
	AZOSource *src = azo_source_new_duplicate(name, code, code_len);
	AZOProgram *prog = azo_program_compile(globals, src, this_impl, this_inst, ret_type, n_args, arg_names, arg_types);
	azo_source_unref(src);
	return prog;
}

void
azo_program_interpret(AZOProgram *prog, AZOInterpreter *intr, AZODataBlock *static_data, unsigned int n_args, AZStoreElement args[], AZValue data[], const AZImplementation **ret_impl, AZValue *ret_val, unsigned int ret_size)
{
	unsigned int prev_frame = azo_interpreter_push_frame (intr, 0);

	AZOInterpreterCtx ictx = {
		.prog = prog,
		.tcode = prog->tcode,
		.tcode_len = prog->tcode_length,
		.static_data = static_data,
		.shared_data = &prog->shared_data,
		.debug = &prog->debug
	};
	azo_intepreter_push_elements (intr, n_args, args, data);
	/* The program signature is the final truth about the argument region (it
	 * includes 'this' for member programs); variadic programs accept any count
	 * of extra arguments beyond the fixed ones */
	unsigned int n_fixed = AZ_SIGNATURE_N_FIXED_ARGS (prog->signature);
	if (AZ_SIGNATURE_IS_VA_ARGS (prog->signature)) {
		assert (n_args >= n_fixed);
	} else {
		assert (n_args == (unsigned int) AZ_SIGNATURE_N_ARGS (prog->signature));
	}
	/* The variadic extras sit between the fixed arguments and the locals */
	intr->frames[prev_frame].locals = intr->frames[prev_frame].elem_base + (n_args - n_fixed);
	/* Pre-allocate the locals region (all local/reserved slots are addressed by
	 * frame position and have to exist before any code runs) */
	for (unsigned int i = n_fixed; i < prog->n_locals; i++) {
		azo_stack_push_value (&intr->stack, NULL, NULL);
	}
	/* The pushed arguments + reserved slots make up the whole frame variable area */
	assert (intr->stack.length == intr->frames[prev_frame].locals + prog->n_locals);
	if (0 && prog->debug.n_terms) {
		AZODebugger *debugger = azo_debugger_new(intr);
		azo_debugger_run(debugger, prog);
		azo_debugger_unref(debugger);
	} else {
		azo_interpreter_run_frame(intr, &ictx);
	}
	/* A return value is only meaningful when the program returned normally - do not
	 * copy it out when it exits with an uncaught exception (the slot is undefined) */
	if (AZ_SIGNATURE_RET_TYPE(prog->signature) && !intr->ctx->az_ctx.exc.type) {
		if (ret_val) {
			const AZImplementation *ignored_impl;
			az_value_transfer (intr->vals[0].impl, ret_impl ? ret_impl : &ignored_impl, ret_val, ret_size, &intr->vals[0].v.value);
		} else if (ret_impl) {
			*ret_impl = intr->vals[0].impl;
		}
	} else {
		if (ret_impl) *ret_impl = NULL;
	}
	unsigned int new_prev = azo_interpreter_pop_frame(intr, &ictx);
	assert(new_prev == prev_frame);
}

void
azo_program_interpret_vals(AZOProgram *prog, AZOInterpreter *intr, AZODataBlock *static_data, unsigned int n_args, const AZImplementation *arg_impls[], const AZValue *arg_vals[], const AZImplementation **ret_impl, AZValue *ret_val, unsigned int ret_size)
{
	/* Translate the impls/vals arrays to store elements (data pointers are
	 * emulated in the whole address space, so the data buffer is NULL) */
	AZStoreElement args[255];
	for (unsigned int i = 0; i < n_args; i++) {
		args[i].impl = arg_impls[i];
		if (arg_impls[i]) {
			AZClass *klass = AZ_CLASS_FROM_IMPL (arg_impls[i]);
			if (AZ_CLASS_IS_BLOCK (klass)) {
				args[i].block = arg_vals[i]->block;
			} else if (klass->instance_size <= 8) {
				memcpy (args[i].val, arg_vals[i], klass->instance_size);
			} else {
				args[i].val_idx = (uintptr_t) arg_vals[i] >> 4;
			}
		}
	}
	azo_program_interpret (prog, intr, static_data, n_args, args, NULL, ret_impl, ret_val, ret_size);
}
