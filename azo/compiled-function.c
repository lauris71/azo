#define __AZO_COMPILED_FUNCTION_C__

/*
* A languge implementation based on AZ
*
* Copyright (C) Lauris Kaplinski 2016
*/

#define DEBUG_CFUNC 0

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <assert.h>

#include <arikkei/arikkei-utils.h>

#include <az/class.h>
#include <az/classes/active-object.h>
#include <az/field.h>
#include <az/packed-value.h>
#include <az/private.h>
#include <az/extend.h>

#include <azo/compiled-function.h>
#include <azo/node.h>

static void aosora_compiled_function_class_init (AZOCompiledFunctionClass *klass);
static void aosora_compiled_function_finalize (AZOCompiledFunctionClass *klass, AZOCompiledFunction *func);

/* AZObject implementation */
static void compiled_function_shutdown (AZObject *obj);
/* AZFunction implementation */
static const AZFunctionSignature *compiled_function_signature(const AZFunctionImplementation *impl, void *inst);
static int compiled_function_invoke(const AZFunctionImplementation *impl, void *inst, unsigned int n_args, AZStoreElement args[], AZValue data[], const AZImplementation **ret_impl, AZValue *ret_val, unsigned int ret_size, AZContext *ctx);

// Method implementations

enum {
	/* Functions */
	FUNC_LIST,
	NUM_PROPERTIES
};

unsigned int
azo_compiled_function_get_type (void)
{
	static unsigned int type = 0;
	if (!type) {
		az_register_type (&type, (const unsigned char *) "AZOCompiledFunction", AZ_TYPE_OBJECT, sizeof (AZOCompiledFunctionClass), sizeof (AZOCompiledFunction), 0, 1, NUM_PROPERTIES,
			(void (*) (AZClass *)) aosora_compiled_function_class_init,
			NULL,
			(void (*) (const AZImplementation *, void *)) aosora_compiled_function_finalize);
	}
	return type;
}

static void
compiled_function_list (AZOCompiledFunction *func)
{
	if (func->prog) {
		azo_program_print_bytecode (func->prog);
	} else {
		fprintf (stdout, "NO CODE");
	}
}

static void
aosora_compiled_function_class_init (AZOCompiledFunctionClass *klass)
{
	az_class_declare_interface ((AZClass *) klass, 0, AZ_TYPE_FUNCTION, ARIKKEI_OFFSET (AZOCompiledFunctionClass, function_impl), 0);
	az_class_define_method_native_va ((AZClass *) klass, FUNC_LIST, (const uint8_t *) "list", (void (*) ()) compiled_function_list, AZ_TYPE_NONE, 0);
	/* Implementation */
	klass->object_class.shutdown = compiled_function_shutdown;
	klass->function_impl.signature = compiled_function_signature;
	klass->function_impl.invoke = compiled_function_invoke;
}

static void
aosora_compiled_function_finalize (AZOCompiledFunctionClass *klass, AZOCompiledFunction *cfunc)
{
	/* The signature is interned (not owned) */
}

static void
compiled_function_shutdown (AZObject *obj)
{
	AZOCompiledFunction *cfunc = (AZOCompiledFunction *) obj;
	if (cfunc->root) {
		azo_node_free_tree (cfunc->root);
		cfunc->root = NULL;
	}
	if (cfunc->prog) {
		azo_program_unref(cfunc->prog);
		cfunc->prog = NULL;
	}
	azo_datablock_clear(&cfunc->static_data);
}

static const
AZFunctionSignature *compiled_function_signature(const AZFunctionImplementation *impl, void *inst)
{
	AZOCompiledFunction *cfunc = (AZOCompiledFunction *) inst;
	return cfunc->signature;
}

static int
compiled_function_invoke (const AZFunctionImplementation *impl, void *inst, unsigned int n_args, AZStoreElement args[], AZValue data[], const AZImplementation **ret_impl, AZValue *ret_val, unsigned int ret_size, AZContext *ctx)
{
	AZOCompiledFunction *cfunc = (AZOCompiledFunction *) inst;

	/* We have to keep reference during invocation */
	az_object_ref ((AZObject *) cfunc);

	azo_context_clear_exception((AZOContext *) ctx);

	if (cfunc->flags & AZO_COMPILED_FUNCTION_FLAG_SKIP_RECEIVER) {
		/* The signature carries a leading receiver argument that the member
		 * call machinery passes but the lambda body does not expect - the
		 * receiver was bound into the closure at creation (this capture) */
		if (n_args < 1) {
			az_object_unref ((AZObject *) cfunc);
			return AZ_EXCEPTION_SIGNATURE_MISMATCH;
		}
		azo_program_interpret(cfunc->prog, cfunc->ctx->intr, &cfunc->static_data, n_args - 1, args + 1, data, ret_impl, ret_val, ret_size);
	} else {
		azo_program_interpret(cfunc->prog, cfunc->ctx->intr, &cfunc->static_data, n_args, args, data, ret_impl, ret_val, ret_size);
	}

	az_object_unref ((AZObject *) cfunc);

	if (ctx->exc.type) return ctx->exc.type;
	return AZ_OK;
}

AZOCompiledFunction *
azo_compiled_function_new(AZOProgram *prog)
{
	/* fixme: Implement subprograms as program values */
	AZOCompiledFunction *cfunc = (AZOCompiledFunction *) az_object_new (AZO_TYPE_COMPILED_FUNCTION);
	cfunc->ctx = prog->ctx;

	cfunc->prog = prog;
	azo_program_ref(prog);
	/* The signature is interned and shared with the program */
	cfunc->signature = prog->signature;

	azo_datablock_init(&cfunc->static_data, prog->n_captures + prog->n_static);
	return cfunc;
}

void
azo_compiled_function_bind (AZOCompiledFunction *cfunc, unsigned int pos, const AZImplementation *impl, void *inst)
{
	if (impl && az_type_is_a(AZ_IMPL_TYPE(impl), AZ_TYPE_ACTIVE_OBJECT)) {
		azo_datablock_set(&cfunc->static_data, pos, impl, inst, AZO_DATABLOCK_FLAG_WEAK | AZO_DATABLOCK_FLAG_FINAL);
	} else {
		azo_datablock_set(&cfunc->static_data, pos, impl, inst, AZO_DATABLOCK_FLAG_FINAL);
	}
}
