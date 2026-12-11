#define __AZO_COMPILER_C__

/*
* A languge implementation based on AZ
*
* Copyright (C) Lauris Kaplinski 2016
*/

static const int debug = 0;

#include <assert.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>

#include <arikkei/arikkei-iolib.h>
#include <arikkei/arikkei-strlib.h>
#include <az/classes/active-object.h>
#include <az/classes/value-array.h>
#include <az/class.h>
#include <az/signature.h>
#include <az/string.h>
#include <az/function.h>
#include <az/function-value.h>
#include <az/field.h>

#include <azo/parser.h>
#include <azo/compiled-function.h>
/* Bytecodes */
#include <azo/bytecode.h>
#include <azo/keyword.h>
#include <azo/errors.h>
#include <azo/defer.h>

#include <azo/compiler/arithmetic.h>
#include <azo/compiler/helpers.h>
#include <azo/compare.h>

#include <azo/compiler/compiler.h>

typedef struct _LValue LValue;

enum {
	/* Stack variable, left is relative position */
	LVALUE_STACK,
	/* Property or attribute, stack(1) is object, stack(0) is property name */
	LVALUE_PROPERTY,
	/* Attribute (arrow operator), stack(1) is object, stack(0) is attribute name */
	LVALUE_ATTRIBUTE,
	/* Property or attribute, stack(1) is object, stack(0) is the name */
	LVALUE_PROPERTY_OR_ATTRIBUTE,
	/* Array element, stack(1) is array, stack(0) is index */
	LVALUE_ELEMENT,
	/* Shared datablock variable */
	LVALUE_SHARED,
	/* Static datablock variable */
	LVALUE_STATIC,
	/* Capture datablock variable (read-only) */
	LVALUE_CAPTURE
};

struct _LValue {
	unsigned int type;
	/* Variable location */
	unsigned int pos;
	/* Datablock flags (AZO_DATABLOCK_FLAG_*) for STORE_VALUE/STORE_CAPTURE */
	unsigned int flags;
	/* Number of elements pushed */
	unsigned int n_elements;
	/* Element/value type for LVALUE_ELEMENT - the assignment conversion target */
	unsigned int elem_type;
};

void
azo_compiler_setup(AZOCompiler *compiler, AZOContext *globals, AZOSource *src)
{
	memset (compiler, 0, sizeof (AZOCompiler));
	compiler->globals = globals;
	compiler->src = src;
	az_object_ref((AZObject *) src);
	compiler->check_args = 1;
}

void
azo_compiler_release(AZOCompiler *compiler)
{
	if (compiler->src) az_object_unref((AZObject *) compiler->src);
	if (compiler->n_frames) {
		for (unsigned int i = 0; i < compiler->n_frames; i++) {
			azo_frame_delete(compiler->frames[i]);
		}
		free(compiler->frames);
	}
}

AZOFrame *
azo_compiler_new_frame(AZOCompiler *comp, AZOFrame *parent, unsigned int capture_this, const AZFunctionSignature *signature)
{
	if (comp->n_frames >= comp->n_frames_allocated) {
		comp->n_frames_allocated += 8;
		comp->frames = realloc(comp->frames, comp->n_frames_allocated * sizeof(AZOFrame *));
	}
	AZOFrame *frame = azo_frame_new (parent, capture_this, signature, comp->debug);
	frame->parent = parent;
	comp->frames[comp->n_frames++] = frame;
	return frame;
}

static void
compile_PUSH_VALUE_const(AZOCompiler *comp, AZOCompilerContext *ctx, const AZImplementation *impl, const AZValue *val, const AZONode *node)
{
	unsigned int pos = azo_frame_append_value (ctx->frame, impl, val);
	azo_code_write_PUSH_VALUE(&ctx->frame->code, pos, node);
	ctx->n_stack += 1;
}

static void
compile_PUSH_VALUE_const_string(AZOCompiler *comp, AZOCompilerContext *ctx, AZString *str, const AZONode *node)
{
	unsigned int pos = azo_frame_append_string (ctx->frame, str);
	azo_code_write_PUSH_VALUE(&ctx->frame->code, pos, node);
	ctx->n_stack += 1;
}

static void
compile_PUSH_VALUE_const_object(AZOCompiler *comp, AZOCompilerContext *ctx, AZObject *obj, const AZONode *node)
{
	unsigned int pos = azo_frame_append_object (ctx->frame, obj);
	azo_code_write_PUSH_VALUE(&ctx->frame->code, pos, node);
	ctx->n_stack += 1;
}

/* End temporary */

static unsigned int compile_sentences (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *expr, AZOSource *src);
static unsigned int compile_sentence (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *expr, AZOSource *src);
static unsigned int compile_block (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src);
static int compile_member_block_ex (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src, unsigned int discard);
void compile_assign_check (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *rhs, unsigned int lhs_type);
static unsigned int compile_select (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src);

/**
 * @brief Updated chained jmp instructions to point to the current instruction pointer.
 * 
 * @param comp The compiler instance.
 * @param ctx The compiler context.
 * @param chain The last jump in the chain
 */
static void
compiler_update_jmp_chain(AZOCompiler *comp, AZOCompilerContext *ctx, unsigned int chain)
{
	AZOCode *code = &ctx->frame->code;
	for (unsigned int loc = chain, next; loc; loc = next) {
		memcpy (&next, code->bc + loc + 1, 4);
		next += loc + 5;
		azo_code_update_JMP32 (code, loc);
	}
}

/* Expressions */

static unsigned int
azo_compiler_compile_constant (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *expr, AZOSource *src)
{
	AZOCode *code = &ctx->frame->code;
	if (expr->type == AZ_TYPE_NONE) {
		/* Constant none is NULL */
		azo_code_write_PUSH_IMMEDIATE (code, AZ_TYPE_NONE, NULL, expr);
		ctx->n_stack += 1;
	} else if (AZ_TYPE_IS_PRIMITIVE (expr->type)) {
		azo_code_write_PUSH_IMMEDIATE (code, expr->type, &expr->value.v, expr);
		ctx->n_stack += 1;
	} else if (expr->type == AZ_TYPE_STRING) {
		compile_PUSH_VALUE_const_string (comp, ctx, expr->value.v.string, expr);
	} else if (az_type_is_a (expr->type, AZ_TYPE_OBJECT)) {
		compile_PUSH_VALUE_const_object (comp, ctx, ( AZObject *) expr->value.v.reference, expr);
	} else if (az_type_is_a (expr->type, AZ_TYPE_REFERENCE)) {
		/* fixme: Implement lookup if already pushed */
		compile_PUSH_VALUE_const (comp, ctx, expr->value.impl, &expr->value.v, expr);
	} else if (az_type_is_a (expr->type, AZ_TYPE_BLOCK)) {
		/* fixme: Implement lookup if already pushed */
		compile_PUSH_VALUE_const (comp, ctx, expr->value.impl, &expr->value.v, expr);
	} else if (az_type_is_a (expr->type, AZ_TYPE_FUNCTION_VALUE)) {
		/* fixme: Implement lookup if already pushed */
		compile_PUSH_VALUE_const (comp, ctx, expr->value.impl, &expr->value.v, expr);
	} else {
		fprintf (stderr, "azo_compiler_compile_constant: Unknown constant type %u\n", expr->type);
		return 0;
	}
	return 1;
}

static int
compile_this(AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	switch (ctx->this_variant) {
		case AZO_COMPILER_NO_THIS:
			fprintf(stderr, "Error: 'this' used in non-method context\n");
			return 0;
		case AZO_COMPILER_THIS_IS_STACK:
			//fprintf(stderr, "This as varaible at frame:%u\n", ctx->this_var_pos);
			azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_DUPLICATE_FRAME, ctx->this_var_pos, node);
			ctx->n_stack += 1;
			break;
		case AZO_COMPILER_THIS_IS_SHARED:
			//fprintf(stderr, "This is shared at pos:%u\n", ctx->this_static_pos);
			azo_code_write_PUSH_VALUE(&ctx->frame->code, ctx->this_static_pos, node);
			ctx->n_stack += 1;
			break;
		case AZO_COMPILER_THIS_IS_CAPTURE:
			//fprintf(stderr, "This is captured at pos:%u\n", ctx->this_capture_pos);
			azo_code_write_PUSH_CAPTURE(&ctx->frame->code, ctx->this_capture_pos, node);
			ctx->n_stack += 1;
			break;
	}
	return 1;
}

/**
 * @brief Assign top of stack to already compiled lvalue
 * 
 * Only LVALUE_STACK, LVALUE_PROPERTY, LVALUE_ATTRIBUTE and LVALUE_ELEMENT allowed
 * 
 */

static unsigned int
compile_assign_to_lvalue (AZOCompiler *comp, AZOCompilerContext *ctx, LValue *lval, const AZONode *expr, unsigned int member_lambda)
{
	AZOCode *code = &ctx->frame->code;
	if (lval->type == LVALUE_STACK) {
		/* [..., prev, ..., value] */
		azo_code_write_ic_u32 (code, AZO_TC_EXCHANGE_FRAME, lval->pos, expr);
		/* [..., value, ..., prev] */
		azo_code_write_POP (code, 1, expr);
		ctx->n_stack -= (1);
		/* [..., value, ...] */
	} else if (lval->type == LVALUE_PROPERTY) {
		/* [instance, key, value] */
		if (member_lambda) {
			azo_code_write_SET_MEMBER_PROPERTY (code, expr);
		} else {
			azo_code_write_SET_PROPERTY (code, expr);
		}
		ctx->n_stack -= 2;
		/* [true] */
		/* [instance, key, value, false] */
		unsigned int finished = azo_code_write_JMP32 (code, JMP_32_IF, 0, expr);
		ctx->n_stack -= 1;
		/* [instance, key, value] */
		azo_code_write_EXCEPTION (code, AZ_EXCEPTION_NOT_FOUND, expr);
		/* [] */
		azo_code_update_JMP32 (code, finished);
	} else if (lval->type == LVALUE_ATTRIBUTE) {
		/* [instance, key, value] */
		azo_code_write_SET_ATTRIBUTE (code, expr);
		ctx->n_stack -= 3;
		/* [] */
	} else if (lval->type == LVALUE_PROPERTY_OR_ATTRIBUTE) {
		/* [instance, key, value] */
		if (member_lambda) {
			azo_code_write_SET_MEMBER_PROPERTY (code, expr);
		} else {
			azo_code_write_SET_PROPERTY (code, expr);
		}
		ctx->n_stack -= 2;
		/* [true] */
		/* [instance, key, value, false] */
		unsigned int finished = azo_code_write_JMP32 (code, JMP_32_IF, 0, expr);
		ctx->n_stack -= 1;
		/* [instance, key, value] (the failed property path preserves its inputs) */
		ctx->n_stack += 3;
		azo_code_write_SET_ATTRIBUTE (code, expr);
		ctx->n_stack -= 3;
		/* [] */
		azo_code_update_JMP32 (code, finished);
	} else if (lval->type == LVALUE_ELEMENT) {
		/* [array, index, value] - assign the value like a typed variable (a[0] = 3.14
		 * behaves as int16 b = 3.14; the literal-exact rule applies only to {..} as ..) */
		if (lval->elem_type) compile_assign_check (comp, ctx, expr, lval->elem_type);
		azo_code_write_ic (code, lval->flags ? WRITE_MAP_ELEMENT : WRITE_ARRAY_ELEMENT, expr);
		ctx->n_stack -= 2;
		/* [array] */
		azo_code_write_POP (code, 1, expr);
		ctx->n_stack -= (1);
		/* [] */
	} else if (lval->type == LVALUE_SHARED) {
		/* [value] */
		azo_code_write_STORE_VALUE (code, lval->pos, lval->flags, expr);
		ctx->n_stack -= 1;
		/* [] */
	} else if (lval->type == LVALUE_STATIC) {
		/* [value] */
		azo_code_write_STORE_CAPTURE (code, lval->pos, lval->flags, expr);
		ctx->n_stack -= 1;
		/* [] */
	} else {
		fprintf (stderr, "Unassignable lvalue type\n");
		return 0;
	}
	return 1;
}

/* Compile LValue expression into LValue structure */
/* Only variable, reference, function call and array element expressions are allowed here */

static unsigned int
compile_lvalue (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *expr, AZOSource *src, LValue *lvalue, unsigned int read_only)
{
	if (expr->term.type == AZO_TERM_VARIABLE) {
		if (expr->term.subtype == AZO_TERM_VARIABLE_LOCAL) {
			/*
			 * Declared in current instance
			 *
			 * No code, bare LValue
			 */
			lvalue->type = LVALUE_STACK;
			//lvalue->pos = comp->current->n_sig_vars + comp->current->n_parent_vars + expr->var_idx;
			lvalue->pos = expr->var_idx;
			lvalue->n_elements = 0;
			return 1;
		} else if (expr->term.subtype == AZO_TERM_VARIABLE_SHARED) {
			/*
			 * Declared in shared datablock
			 *
			 * No code, bare LValue
			 */
			lvalue->type = LVALUE_SHARED;
			lvalue->pos = expr->var_idx;
			lvalue->flags = (expr->term.flags & AZO_VARIABLE_FLAG_WEAK) ? AZO_DATABLOCK_FLAG_WEAK : 0;
			lvalue->n_elements = 0;
			return 1;
		} else if (expr->term.subtype == AZO_TERM_VARIABLE_STATIC) {
			/*
			 * Declared in static datablock (after captures)
			 *
			 * No code, bare LValue
			 */
			lvalue->type = LVALUE_STATIC;
			lvalue->pos = ctx->frame->n_captures + expr->var_idx;
			lvalue->flags = (expr->term.flags & AZO_VARIABLE_FLAG_WEAK) ? AZO_DATABLOCK_FLAG_WEAK : 0;
			lvalue->n_elements = 0;
			return 1;
		} else if (expr->term.subtype == AZO_TERM_VARIABLE_CAPTURE) {
			/*
			 * Declared in parent frame
			 *
			 * No code, bare LValue
			 */
			// fixme: Track writable static declarations
			if (!read_only) {
				fprintf (stderr, "Parent variable in writable lvalue\n");
				return 0;
			}
			lvalue->type = LVALUE_CAPTURE;
			lvalue->pos = expr->var_idx;
			lvalue->n_elements = 0;
			return 1;
		} else {
			fprintf (stderr, "compile_lvalue: Invalid variable subtype %u\n", expr->term.subtype);
			return 0;
		}
	} else if (expr->term.type == AZO_TERM_REFERENCE) {
		if (expr->term.subtype == AZO_TERM_REFERENCE_PROPERTY) {
			lvalue->type = LVALUE_PROPERTY;
			AZONode *left = expr->children;
			AZONode *right = left->next;
			if (!azo_compiler_compile_expression (comp, ctx, left, src)) return 0;
			compile_PUSH_VALUE_const_string (comp, ctx, right->value.v.string, expr);
			lvalue->n_elements = 2;
		} else if (expr->term.subtype == AZO_TERM_REFERENCE_ATTRIBUTE) {
			lvalue->type = LVALUE_ATTRIBUTE;
			AZONode *left = expr->children;
			AZONode *right = left->next;
			if (!azo_compiler_compile_expression (comp, ctx, left, src)) return 0;
			compile_PUSH_VALUE_const_string (comp, ctx, right->value.v.string, expr);
			lvalue->n_elements = 2;
		} else if (expr->term.subtype == AZO_TERM_REFERENCE_PROPERTY_OR_ATTRIBUTE) {
			lvalue->type = LVALUE_PROPERTY_OR_ATTRIBUTE;
			AZONode *left = expr->children;
			AZONode *right = left->next;
			if (!azo_compiler_compile_expression (comp, ctx, left, src)) return 0;
			compile_PUSH_VALUE_const_string (comp, ctx, right->value.v.string, expr);
			lvalue->n_elements = 2;
		} else {
			fprintf (stderr, "compile_lvalue: Invalid expression subtype %u\n", expr->term.subtype);
			return 0;
		}
	} else if (expr->term.type == AZO_TERM_ARRAY_ELEMENT) {
		AZONode *left = expr->children;
		/* A variadic tail is read-only: it cannot be an assignment target */
		if (left->term.type == AZO_TERM_VARIABLE && left->term.subtype == AZO_TERM_VARIABLE_VARARG) {
			fprintf (stderr, "compile_lvalue: cannot assign to a variadic argument\n");
			return 0;
		}
		lvalue->type = LVALUE_ELEMENT;
		AZONode *right = left->next;
		if (!azo_compiler_compile_expression (comp, ctx, left, src)) return 0;
		/* Dispatch by the base type: known list -> array write, else map/dispatch */
		unsigned int base_type = left->type;
		lvalue->flags = (base_type && (az_type_is_a (base_type, AZ_TYPE_LIST) || az_type_is_a (base_type, AZ_TYPE_VALUE_ARRAY))) ? 0 : 1;
		/* Assignment conversion target: array<T> -> T, map<K,V> -> V (the value written) */
		lvalue->elem_type = 0;
		if (base_type && AZ_TYPE_IS_SIGNATURE (base_type)) {
			const AZSignature *sig = az_signature_from_type (base_type);
			if (sig && (sig->head_type == AZ_TYPE_LIST) && (sig->n_params == 1)) {
				lvalue->elem_type = sig->params[0];
			} else if (sig && (sig->head_type == AZ_TYPE_MAP) && (sig->n_params == 2)) {
				lvalue->elem_type = sig->params[1];
			}
		}
		if (!azo_compiler_compile_expression (comp, ctx, right, src)) return 0;
		lvalue->n_elements = 2;
	} else {
		fprintf (stderr, "compile_lvalue: Invalid expression type\n");
		return 0;
	}
	return 1;
}

static void
compile_call_inst_func_args (AZOCompiler *comp, AZOCompilerContext *ctx, unsigned int n_args, const AZONode *expr)
{
	AZOCode *code = &ctx->frame->code;
	/* [inst, func, arg1...] */
	azo_code_write_ic_u8 (code, AZO_TC_INVOKE_MEMBER, n_args, expr);
	ctx->n_stack -= (n_args);
	/* [inst, retval] */
	azo_code_write_REMOVE(code, 1, 1, NULL);
	ctx->n_stack -= (1);
	/* [retval] */
}

static unsigned int
compile_call_property_or_attribute_ (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *func, const AZONode *list, AZOSource *src)
{
	unsigned int is_member_function, is_class, not_active_obj, no_static_function, invalid_type, finished, finished_2, finished_3;
	AZOCode *code = &ctx->frame->code;
	/* The alternative invocation paths rejoin with different tracked depths;
	 * reconcile at the end against the known net effect ([inst, name] -> [retval]) */
	unsigned int saved_stack = ctx->n_stack;

	/* [inst, name] */
	azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_DUPLICATE, 1, func);
	ctx->n_stack += 1;
	/* [inst, name, inst] */
	unsigned int n_args = 1;
	for (const AZONode *child = list->children; child; child = child->next) {
		azo_compiler_compile_expression (comp, ctx, child, src);
		n_args += 1;
	}
	/* Instance, String, This, Arguments */
	/* Try GET_FUNCTION */
	/* Instance, String, Arguments */
	azo_code_write_GET_FUNCTION(code, n_args, func);
	ctx->n_stack += 1;
	/* Instance, String, Arguments, Function|null */
	azo_code_compile_last_is_none (ctx, code, NULL, &is_member_function, func);

	/* Instance, String, Arguments, null */
	azo_code_write_POP (code, 1, func);
	ctx->n_stack -= (1);
	/* Instance, String, Arguments */
	azo_code_compile_type_is_immediate (ctx, code, AZO_TC_TYPE_EQUALS_IMMEDIATE, n_args + 1, AZ_TYPE_CLASS, &is_class, NULL, func);

	/* Try GET_ATTRIBUTE */
	/* Instance, String, Arguments */
	azo_code_compile_type_is_immediate (ctx, code, AZO_TC_TYPE_IMPLEMENTS_IMMEDIATE, n_args + 1, AZ_TYPE_ATTRIBUTE_DICT, NULL, &not_active_obj, func);
	/* ActiveObj, String, Arguments */
	azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_DUPLICATE, n_args + 1, func);
	ctx->n_stack += 1;
	azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_DUPLICATE, n_args + 1, func);
	ctx->n_stack += 1;
	azo_code_write_GET_ATTRIBUTE(code, func);
	ctx->n_stack -= 1;
	/* ActiveObj, String, Arguments, Value|null */
	azo_code_compile_type_is_immediate (ctx, code, AZO_TC_TYPE_IMPLEMENTS_IMMEDIATE, 0, AZ_TYPE_FUNCTION, NULL, &invalid_type, func);
	/* ActiveObj, String, Arguments, Function */

	/* Invoke member function */
	azo_code_update_JMP32 (code, is_member_function);
	/* Instance, String, Arguments, Function */
	azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_EXCHANGE, n_args + 1, func);
	/* Instance, Function, Arguments, String */
	azo_code_write_POP (code, 1, func);
	ctx->n_stack -= (1);
	/* Instance, Function, Arguments */
	compile_call_inst_func_args (comp, ctx, n_args, func);
	/* Retval */
	finished = azo_code_write_JMP32 (code, JMP_32, 0, func);

	/* Try GET_STATIC_FUNCTION */
	azo_code_update_JMP32 (code, is_class);
	n_args -= 1;
	/* Class, String, Class, Arguments */
	azo_code_write_REMOVE (code, n_args, 1, func);
	ctx->n_stack -= (1);
	/* Class, String, Arguments */
	azo_code_write_GET_STATIC_FUNCTION(code, n_args, 0, func);
	ctx->n_stack += 1;
	/* Class, String, Arguments, Function | null */
	azo_code_compile_last_is_none (ctx, code, &no_static_function, NULL, func);

	/* Class, String, Arguments, Function */
	azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_EXCHANGE, n_args + 1, func);
	/* Class, Function, Arguments, String */
	azo_code_write_POP (code, 1, func);
	ctx->n_stack -= (1);
	/* Class, Function, Arguments */
	compile_call_inst_func_args (comp, ctx, n_args, func);
	/* Retval */
	finished_2 = azo_code_write_JMP32 (code, JMP_32, 0, func);

	/* Value */
	azo_code_update_JMP32 (code, no_static_function);
	azo_code_update_JMP32 (code, not_active_obj);
	azo_code_write_EXCEPTION (code, AZ_EXCEPTION_NOT_FOUND, func);
	finished_3 = azo_code_write_JMP32 (code, JMP_32, 0, func);
	azo_code_update_JMP32 (code, invalid_type);
	azo_code_write_EXCEPTION (code, AZ_EXCEPTION_INVALID_TYPE, func);
	azo_code_update_JMP32 (code, finished);
	azo_code_update_JMP32 (code, finished_2);
	azo_code_update_JMP32 (code, finished_3);
	/* [retval] */
	ctx->n_stack = saved_stack - 1;
	return 1;
}

static unsigned int
compile_call_static (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *inst, const AZONode *name, const AZONode *list, unsigned int n_args, unsigned int type, AZOSource *src)
{
	unsigned int not_exact_sig, finished;
	AZOCode *code = &ctx->frame->code;

	//azo_compiler_write_DEBUG_STRING(comp, ctx, "static", name);
	//azo_compiler_write_DEBUG_STACK(comp, ctx, name);
	/* [inst, name, arg1...] */
	azo_code_write_GET_STATIC_FUNCTION(code, n_args, type, name);
	ctx->n_stack += 1;
	/* [inst, name, arg1..., func|null] */
	azo_code_compile_type_is_immediate (ctx, code, AZO_TC_TYPE_EQUALS_IMMEDIATE, 0, AZ_TYPE_NONE, &not_exact_sig, NULL, name);

	/* Function property with exact signature */
	/* [inst, name, arg1..., func] */
	/* fixme: If we can ensure that properties store strict interfaces we can omit this */
	azo_code_write_ic_u32(code, AZO_TC_GET_INTERFACE_IMMEDIATE, AZ_TYPE_FUNCTION, name);
	/* [inst, name, arg1..., func] */
	azo_code_write_REMOVE(code, n_args + 1, 2, name);
	ctx->n_stack -= (2);
	/* [arg1..., func] */
	if (n_args) azo_code_write_ROLL(code, n_args, name);
	/* [func, arg1...] */
	azo_code_write_ic_u8(code, AZO_TC_INVOKE, n_args, name);
	ctx->n_stack -= (n_args);
	/* [retval] */
	finished = azo_code_write_JMP32 (code, JMP_32, 0, name);

	/* [inst, inst, name, arg1..., null] */
	azo_code_update_JMP32 (code, not_exact_sig);
	azo_code_write_EXCEPTION (code, AZ_EXCEPTION_NOT_FOUND, name);
	azo_code_update_JMP32 (code, finished);
	return 1;
}

static unsigned int
compile_call_property_lookup (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *name, const AZONode *list,
	unsigned int n_args, unsigned int *not_property, unsigned int *finished, AZOSource *src)
{
	unsigned int not_exact_sig, not_member_sig, not_prop;
	AZOCode *code = &ctx->frame->code;
	/* The lookup attempt paths rejoin with different tracked depths; reconcile
	 * at the end against the net effect ([inst, name, args] -> [retval]) */
	unsigned int saved_stack = ctx->n_stack;

	/* [inst, name, arg1...] */
	//azo_compiler_write_DEBUG_STRING(comp, ctx, "get function A", name);
	//azo_compiler_write_DEBUG_STACK(comp, ctx, name);
	azo_code_write_GET_FUNCTION(code, n_args, name);
	ctx->n_stack += 1;
	/* [inst, name, arg1..., func|null] */
	azo_code_compile_type_is_immediate (ctx, code, AZO_TC_TYPE_EQUALS_IMMEDIATE, 0, AZ_TYPE_NONE, &not_exact_sig, NULL, name);

	/* Function property with exact signature */
	/* [inst, name, arg1..., func] */
	/* fixme: If we can ensure that properties store strict interfaces we can omit this */
	azo_code_write_ic_u32(code, AZO_TC_GET_INTERFACE_IMMEDIATE, AZ_TYPE_FUNCTION, name);
	/* [inst, name, arg1..., func] */
	azo_code_write_REMOVE(code, n_args + 1, 2, name);
	ctx->n_stack -= (2);
	/* [arg1..., func] */
	if (n_args) azo_code_write_ROLL(code, n_args, name);
	/* [func, arg1...] */
	azo_code_write_ic_u8(code, AZO_TC_INVOKE, n_args, name);
	ctx->n_stack -= (n_args);
	/* [retval] */
	*finished = azo_code_write_JMP32 (code, JMP_32, 0, name);

	/* Try member signature */
	azo_code_update_JMP32 (code, not_exact_sig);
	/* [inst, name, arg1..., null] */
	azo_code_write_POP (code, 1, name);
	ctx->n_stack -= (1);
	/* [inst, name, arg1...] */
	azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_DUPLICATE, n_args + 1, name);
	ctx->n_stack += 1;
	/* [inst, name, arg1..., inst] */
	if (n_args) azo_code_write_ROLL(code, n_args, name);
	/* [inst, name, inst, arg1...] */
	azo_code_write_GET_FUNCTION(code, n_args + 1, name);
	ctx->n_stack += 1;
	/* [inst, name, inst, arg1..., func|null] */
	azo_code_compile_type_is_immediate (ctx, code, AZO_TC_TYPE_EQUALS_IMMEDIATE, 0, AZ_TYPE_NONE, &not_member_sig, NULL, name);

	/* Function property with member signature */
	/* [inst, name, inst, arg1..., func] */
	/* fixme: If we can ensure that properties store strict interfaces we can omit this */
	azo_code_write_ic_u32(code, AZO_TC_GET_INTERFACE_IMMEDIATE, AZ_TYPE_FUNCTION, name);
	/* [inst, name, inst, arg1..., func] */
	azo_code_write_REMOVE(code, n_args + 2, 2, name);
	ctx->n_stack -= (2);
	/* [inst, arg1..., func] */
	azo_code_write_ROLL(code, n_args + 1, name);
	/* [func, inst, arg1...] */
	azo_code_write_ic_u8(code, AZO_TC_INVOKE, n_args + 1, name);
	ctx->n_stack -= (n_args + 1);
	/* [retval] */
	*finished = azo_code_write_JMP32 (code, JMP_32, *finished, name);

#if 1
	/* Plain property */
	azo_code_update_JMP32 (code, not_member_sig);
	/* [inst, name, inst, arg1..., null] */
	azo_code_write_POP (code, 1, name);
	ctx->n_stack -= (1);
	/* [inst, name, inst, arg1...] */
	azo_code_write_DUPLICATE(code, n_args + 2, name);
	ctx->n_stack += 1;
	azo_code_write_DUPLICATE(code, n_args + 2, name);
	ctx->n_stack += 1;
	/* [inst, name, inst, arg1..., inst, name] */
	azo_code_write_GET_PROPERTY(code, name);
	ctx->n_stack -= 1;
	/* [inst, name, inst, arg1..., value|null] */
	azo_code_compile_type_is_immediate (ctx, code, AZO_TC_TYPE_EQUALS_IMMEDIATE, 0, AZ_TYPE_NONE, &not_prop, NULL, name);
	/* [inst, name, inst, arg1..., value] */
	azo_code_write_ROLL(code, n_args + 1, name);
	/* [inst, name, value, inst, arg1... */
	azo_code_write_ic_u8(code, AZO_TC_INVOKE_MEMBER, n_args + 1, name);
	ctx->n_stack -= (n_args + 1);
	/* [inst, name, retval] */
	azo_code_write_REMOVE(code, 1, 2, name);
	ctx->n_stack -= (2);
	/* [retval] */
	*finished = azo_code_write_JMP32 (code, JMP_32, *finished, name);
	azo_code_update_JMP32(code, not_prop);
	/* [inst, name, inst, arg1..., null] */
	azo_code_write_REMOVE(code, n_args + 1, 1, name);
	ctx->n_stack -= (1);
	/* [inst, name, arg1..., null] */
	*not_property = azo_code_write_JMP32 (code, JMP_32, 0, name);
	ctx->n_stack = saved_stack - n_args - 1;
#else
	/* Plain property */
	azo_code_update_JMP32 (code, not_member_sig);
	/* [inst, name, inst, arg1..., null] */
	azo_code_write_POP (code, 1, name);
	ctx->n_stack -= (1);
	/* [inst, name, inst, arg1...] */
	azo_code_write_DUPLICATE(code, n_args + 2, name);
	ctx->n_stack += 1;
	azo_code_write_DUPLICATE(code, n_args + 2, name);
	ctx->n_stack += 1;
	/* [inst, name, inst, arg1..., inst, name] */
	azo_code_write_REMOVE(code, n_args + 2, 1, name);
	ctx->n_stack -= (1);
	/* [inst, name, arg1..., inst, name] */
	azo_code_write_GET_PROPERTY(code, name);
	ctx->n_stack -= 1;
	/* [inst, name, arg1..., value|null] */
	azo_code_compile_type_is_immediate (ctx, code, AZO_TC_TYPE_EQUALS_IMMEDIATE, 0, AZ_TYPE_NONE, not_property, NULL, name);
	/* [inst, name, arg1..., value] */
	azo_code_write_ROLL(code, n_args + 1, name);
	/* [inst, name, value, arg1... */
	azo_code_write_ic_u8(code, AZO_TC_INVOKE_MEMBER, n_args + 1, name);
	ctx->n_stack -= (n_args + 1);
	/* [inst, name, retval] */
	azo_code_write_REMOVE(code, 1, 2, name);
	ctx->n_stack -= (2);
	/* [retval] */
	*finished = azo_code_write_JMP32 (code, JMP_32, *finished, name);
#endif
	return 1;
}

static unsigned int
compile_call_property (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *inst, const AZONode *name, const AZONode *list, unsigned int n_args, AZOSource *src)
{
	unsigned int not_property, finished;
	AZOCode *code = &ctx->frame->code;
	unsigned int result = compile_call_property_lookup(comp, ctx, name, list, n_args, &not_property, &finished, src);
	if (!result) return 0;
	compiler_update_jmp_chain(comp, ctx, not_property);
	/* [arg1..., null] (this path throws and does not rejoin; the success paths
	 * were already reconciled at the end of compile_call_property_lookup) */
	azo_code_write_POP (code, 1, name);
	/* [arg1...] */
	azo_code_write_EXCEPTION (code, AZ_EXCEPTION_NOT_FOUND, name);
	compiler_update_jmp_chain(comp, ctx, finished);
	return result;
}

/*
 * compile_call_attribute - call a function stored as an attribute
 *
 * Stack after completion: [result]
 * 
 * We push the instance as the zeroeth argument, function ignores it if signature does not have this
 */
static unsigned int
compile_call_attribute (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *inst, const AZONode *name, const AZONode *list, unsigned int n_args, AZOSource *src)
{
	AZOCode *code = &ctx->frame->code;
	/* [inst, name, arg1...] */
	//azo_compiler_write_DEBUG_STRING(comp, ctx, "attribute A", name);
	//azo_compiler_write_DEBUG_STACK(comp, ctx, name);
	azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_DUPLICATE, n_args + 1, inst);
	ctx->n_stack += 1;
	/* [inst, name, arg1..., inst] */
	if (!inst->type || !az_type_is_a(inst->type, AZ_TYPE_ATTRIBUTE_DICT)) {
		azo_code_write_ic_u32 (code, AZO_TC_GET_INTERFACE_IMMEDIATE, AZ_TYPE_ATTRIBUTE_DICT, inst);
	}
	/* [inst, name, arg1..., adict] */
	azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_DUPLICATE, n_args + 1, name);
	ctx->n_stack += 1;
	/* [inst, name, arg1..., adict, name] */
	azo_code_write_GET_ATTRIBUTE(code, name);
	ctx->n_stack -= 1;
	/* [inst, name, arg1..., value|null] */
	/* Get interface throws on null */
	azo_code_write_ic_u32 (code, AZO_TC_GET_INTERFACE_IMMEDIATE, AZ_TYPE_FUNCTION, name);
	/* [inst, name, arg1..., function */
	azo_code_write_REMOVE(&ctx->frame->code, n_args + 1, 1, name);
	ctx->n_stack -= (1);
	/* [inst, arg1..., function */
	azo_code_write_ROLL(code, n_args + 1, name);
	/* [function, inst, arg1... */
	azo_code_write_ic_u8 (code, AZO_TC_INVOKE_MEMBER, n_args + 1, name);
	ctx->n_stack -= (n_args + 1);
	/* [retval] */
	return 1;
}

static unsigned int
compile_call_property_or_attribute (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *func, const AZONode *list, unsigned int n_args, AZOSource *src)
{
	unsigned int not_property, finished;
	AZOCode *code = &ctx->frame->code;
	/* [inst, name, arg1...] */
	unsigned int saved_stack = ctx->n_stack;
	unsigned int result = compile_call_property_lookup(comp, ctx, func, list, n_args, &not_property, &finished, src);
	if (!result) return 0;
	compiler_update_jmp_chain(comp, ctx, not_property);
	/* [inst, name, arg1..., null] */
	azo_code_write_POP (code, 1, func);
	/* The attribute path starts from the entry depth (the lookup attempt is discarded) */
	ctx->n_stack = saved_stack;
	compile_call_attribute(comp, ctx, func, func, list, n_args, src);
	compiler_update_jmp_chain(comp, ctx, finished);
	return result;
}

static unsigned int
compile_function_call_member (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	AZONode *base = node->children;
	AZONode *name = base->next;
	AZONode *list = name->next;
	if (!azo_compiler_compile_expression (comp, ctx, base, src)) return 0;
	compile_PUSH_VALUE_const_string (comp, ctx, name->value.v.string, name);
	/* [inst, name] */
	unsigned int n_args = 0;
	for (const AZONode *child = list->children; child; child = child->next) {
		azo_compiler_compile_expression (comp, ctx, child, src);
		n_args += 1;
	}
	/* [inst, name, arg1...] */
	switch (node->term.subtype) {
		case AZO_TERM_FUNCTION_CALL_PROPERTY:
			compile_call_property(comp, ctx, base, name, list, n_args, src);
			break;
		case AZO_TERM_FUNCTION_CALL_ATTRIBUTE:
			compile_call_attribute(comp, ctx, base, name, list, n_args, src);
			break;
		case AZO_TERM_FUNCTION_CALL_PROPERTY_OR_ATTRIBUTE:
			compile_call_property_or_attribute(comp, ctx, node, list, n_args, src);
			break;
		case AZO_TERM_FUNCTION_CALL_STATIC:
			/* 'new' is parameterized by the constructed type (resolve_new keeps it in
			 * node->type) so the wrapper 'new' is found; other static calls resolve
			 * against the class (lookup type 0 -> query_type_of) */
			{
				unsigned int lookup_type = 0;
				if (name->value.v.string && !strcmp ((const char *) name->value.v.string->str, "new")) {
					lookup_type = node->type;
				}
				compile_call_static(comp, ctx, base, name, list, n_args, lookup_type, src);
			}
			break;
		default:
			fprintf (stderr, "compile_function_call_member: Unknown function call type %u\n", node->term.subtype);
			return 0;
	}
	return 1;
}

static unsigned int
compile_call_plain (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *func, const AZONode *list, AZOSource *src)
{
	AZOCode *code = &ctx->frame->code;
	/* We have to compile arguments before anything else is pushed to stack su member blocks get correct this value */
	unsigned int n_args = 0;
	for (AZONode *child = list->children; child; child = child->next) {
		azo_compiler_compile_expression (comp, ctx, child, src);
		n_args += 1;
		if (n_args > 32) {
			fprintf(stderr, "Too many function arguments: %d\n", n_args);
			return 1;
		}
	}
	/* [arg1...] */
	if (!azo_compiler_compile_expression(comp, ctx, func, src)) return 0;
	/* [arg1..., func] */
	if (!func->type || !az_type_is_a (func->type, AZ_TYPE_FUNCTION)) {
		azo_code_write_ic_u32 (code, AZO_TC_GET_INTERFACE_IMMEDIATE, AZ_TYPE_FUNCTION, func);
	}
	if (n_args) azo_code_write_ROLL(code, n_args, func);
	/* [func, arg1...] */
	azo_code_write_ic_u8 (code, AZO_TC_INVOKE, n_args, func);
	ctx->n_stack -= (n_args);
	/* [retval] */
	return 0;
}

static unsigned int
compile_function_call (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src, unsigned int silent)
{
	AZOCode *code = &ctx->frame->code;
	if (node->term.subtype == AZO_TERM_FUNCTION_CALL_PLAIN) {
		AZONode *func = node->children;
		AZONode *list = func->next;
		unsigned int result = compile_call_plain (comp, ctx, func, list, src);
		if (result) return 0;
	} else {
		if (!compile_function_call_member (comp, ctx, node, src)) return 0;
	}
	if (silent) {
		azo_code_write_POP (code, 1, node);
		ctx->n_stack -= (1);
	}
	return 1;
}

static unsigned int
compile_prefix_arithmetic (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *expr, const AZONode *left, AZOSource *src, unsigned int silent)
{
	AZOCode *code = &ctx->frame->code;
	LValue lval;
	if (silent) {
		if (!compile_lvalue (comp, ctx, left, src, &lval, 0)) return 0;
		/* LValue */
		if (expr->term.subtype == AZO_TERM_PREFIX_INCREMENT) {
			if (!azo_compiler_compile_increment (comp, ctx, left, expr, src)) return 0;
		} else if (expr->term.subtype == AZO_TERM_PREFIX_DECREMENT) {
			if (!azo_compiler_compile_decrement (comp, ctx, left, expr, src)) return 0;
		} else {
			fprintf (stderr, "compile_prefix_arithmetic: Invalid expression subtype %u\n", expr->term.subtype);
			return 0;
		}
		/* LValue, Value */
		compile_assign_to_lvalue (comp, ctx, &lval, NULL, 0);
	} else {
		azo_code_write_PUSH_EMPTY (code, AZ_TYPE_NONE, expr);
		ctx->n_stack += 1;
		/* null */
		if (!compile_lvalue (comp, ctx, left, src, &lval, 0)) return 0;
		/* null, [LValue] */
		if (expr->term.subtype == AZO_TERM_PREFIX_INCREMENT) {
			if (!azo_compiler_compile_increment (comp, ctx, left, expr, src)) return 0;
		} else if (expr->term.subtype == AZO_TERM_PREFIX_DECREMENT) {
			if (!azo_compiler_compile_decrement (comp, ctx, left, expr, src)) return 0;
		} else {
			fprintf (stderr, "compile_prefix_arithmetic: Invalid expression subtype %u\n", expr->term.subtype);
			return 0;
		}
		/* null, [LValue], Value */
		azo_code_write_EXCHANGE (code, lval.n_elements + 1, expr);
		/* Value, [LValue], null */
		azo_code_write_POP(code, 1, expr);
		ctx->n_stack -= (1);
		/* Value, [LValue] */
		azo_code_write_DUPLICATE (code, lval.n_elements, expr);
		ctx->n_stack += 1;
		/* Value, [LValue], Value */
		compile_assign_to_lvalue (comp, ctx, &lval, NULL, 0);
		/* Value */
	}

	return 1;
}

static unsigned int
compile_prefix (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *expr, const AZONode *left, AZOSource *src)
{
	AZOCode *code = &ctx->frame->code;
	if (expr->term.subtype == AZO_TERM_PREFIX_PLUS) {
		if (!azo_compiler_compile_expression (comp, ctx, left, src)) return 0;
		/* NOP */
	} else if (expr->term.subtype == AZO_TERM_PREFIX_MINUS) {
		if (!azo_compiler_compile_expression (comp, ctx, left, src)) return 0;
		azo_code_write_ic (code, AZO_TC_NEGATE, expr);
	} else if (expr->term.subtype == AZO_TERM_PREFIX_NOT) {
		if (!azo_compiler_compile_expression (comp, ctx, left, src)) return 0;
		azo_code_write_ic (code, AZO_TC_LOGICAL_NOT, expr);
	} else if (expr->term.subtype == AZO_TERM_PREFIX_TILDE) {
		if (!azo_compiler_compile_tilde (comp, ctx, left, src)) return 0;
	} else if (expr->term.subtype == AZO_TERM_PREFIX_INCREMENT) {
		if (!compile_prefix_arithmetic (comp, ctx, expr, left, src, 0)) return 0;
	} else if (expr->term.subtype == AZO_TERM_PREFIX_DECREMENT) {
		if (!compile_prefix_arithmetic (comp, ctx, expr, left, src, 0)) return 0;
	} else {
		fprintf (stderr, "compile_prefix: Unimplemented or unknown prefix type %u\n", left->term.subtype);
		return 0;
	}
	return 1;
}

static unsigned int
compile_suffix (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *expr, const AZONode *left, AZOSource *src, unsigned int silent)
{
	LValue lval;
	if (!silent) {
		/* Push original value */
		/* fixme: Do it more intelligently */
		if (!azo_compiler_compile_expression (comp, ctx, left, src)) return 0;
	}
	/* Set variable target */
	if (!compile_lvalue (comp, ctx, left, src, &lval, 0)) return 0;
	/* Calculate new value */
	if (expr->term.subtype == AZO_TERM_SUFFIX_INCREMENT) {
		if (!azo_compiler_compile_increment (comp, ctx, left, expr, src)) return 0;
	} else if (expr->term.subtype == AZO_TERM_SUFFIX_DECREMENT) {
		if (!azo_compiler_compile_decrement (comp, ctx, left, expr, src)) return 0;
	} else {
		fprintf (stderr, "compile_suffix: Invalid expression subtype %u\n", expr->term.subtype);
		return 0;
	}
	compile_assign_to_lvalue (comp, ctx, &lval, NULL, 0);
	return 1;
}

#define noDEBUG_FUNCTION

static unsigned int
compile_function (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	AZONode *type, *args, *body;
	AZONode *child;
	AZOProgram *prog;
	AZOCompiledFunction *cfunc;
	AZOCode *code = &ctx->frame->code;
	type = node->children;
	args = type->next;
	body = args->next;

	/* Return type */
	assert (type->term.type == AZO_TERM_TYPE);
	unsigned int ret_type = type->type;
	unsigned int n_args = 0;
	unsigned int arg_types[32];
	unsigned int sig_flags = 0;
	/* Argument types */
	for (AZONode *arg = args->children; arg; arg = arg->next) {
		/* Children are AZO_TERM_ARGUMENT_DECLARATION, first grandchild is either CONSTANT or TYPE, in both cases node->type is correct type  */
		AZONode *type = arg->children;
		assert(type->type != 0);
		/* The variadic tail is the last argument and carries the element type */
		if (arg->term.subtype == AZO_TERM_ARGUMENT_DECLARATION_VARARG) sig_flags |= AZ_SIGNATURE_FLAG_VA_ARGS;
		arg_types[n_args++] = type->type;
	}
	/* Compile function body in it's own resolved frame */
	assert(node->frame_idx < comp->n_frames);
	AZOFrame *func_frame = comp->frames[node->frame_idx];

	AZOCompilerContext func_ctx = *ctx;
	func_ctx.signature = az_function_signature_new(sig_flags, ret_type, n_args, arg_types);
	func_ctx.frame = func_frame;
	/* The function's frame starts with an empty evaluation stack */
	func_ctx.n_stack = 0;
	/* Each function frame tracks its own temporaries (args are frame variables) */
	func_ctx.n_stack = 0;
	
	prog = azo_compiler_compile(comp, &func_ctx, body, src);
	/* Restore the previous frame */

	if (!prog) {
		fprintf (stderr, "compile_function: error compiling function\n");
		return 0;
	}

	compile_PUSH_VALUE_const(comp, ctx, AZ_IMPL_FROM_TYPE(AZO_TYPE_PROGRAM), (const AZValue *) &prog, node);
	/* program */
	if (func_frame->this_is_captured) {
		// fixme: This should be fetched from context
		compile_this(comp, ctx, node, src);
		/* program [this] */
	}
	for (AZOVariableList *list = func_frame->parent_vars; list; list = list->next) {
		/* list->var.parent is variable in *current* frame */
		AZOVariable *var = list->var.parent;
		if (var->parent) {
			azo_code_write_PUSH_CAPTURE(code, var->pos, node);
			ctx->n_stack += 1;
		} else if (var->flags & AZO_VARIABLE_FLAG_STATIC) {
			azo_code_write_PUSH_CAPTURE(code, ctx->frame->n_captures + var->pos, node);
			ctx->n_stack += 1;
		} else if (var->flags & AZO_VARIABLE_FLAG_SHARED) {
			azo_code_write_PUSH_VALUE(code, var->pos, node);
			ctx->n_stack += 1;
		} else {
			azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_DUPLICATE_FRAME, var->pos, node);
			ctx->n_stack += 1;
		}
	}
	/* program [this] val1 ... */
	azo_code_write_ic_u32(code, AZO_TC_CLOSURE, prog->n_captures, node);
	ctx->n_stack -= (prog->n_captures);
	/* closure */

	azo_program_unref(prog);

	return 1;
}

static unsigned int
compile_array_literal (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src, unsigned int elem_type)
{
	const AZONode *child;
	unsigned int size = 0, idx = 0;
	AZOCode *code = &ctx->frame->code;

	for (child = node->children; child; child = child->next) size += 1;
	/* Create new array (the signature arg - element type - is taken from the stack) */
	azo_code_write_PUSH_IMMEDIATE (code, AZ_TYPE_UINT32, (const AZValue *) &size, node);
	ctx->n_stack += 1;
	azo_code_write_PUSH_IMMEDIATE (code, AZ_TYPE_UINT32, (const AZValue *) &elem_type, node);
	ctx->n_stack += 1;
	azo_code_write_ic (code, NEW_ARRAY, node);
	ctx->n_stack -= 1;
	for (child = node->children; child; child = child->next) {
		azo_code_write_PUSH_IMMEDIATE (code, AZ_TYPE_UINT32, (const AZValue *) &idx, node);
		ctx->n_stack += 1;
		azo_compiler_compile_expression (comp, ctx, child, src);
		/* Elements are converted to the element type exactly (throw on any lossy
		 * narrowing), like a call argument but strict - {1,300} as array<int8> throws */
		if (elem_type != AZ_TYPE_ANY) {
			azo_code_write_ic_u32 (code, AZO_TC_CONVERT_TYPE_EXACT, elem_type, node);
		}
		azo_code_write_ic (code, WRITE_ARRAY_ELEMENT, node);
		ctx->n_stack -= 2;
		idx += 1;
	}
	return 1;
}

static unsigned int
compile_map_literal (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src, unsigned int key_type, unsigned int val_type)
{
	const AZONode *key;
	unsigned int n_pairs = 0;
	AZOCode *code = &ctx->frame->code;
	for (const AZONode *c = node->children; c; c = c->next) n_pairs += 1;
	n_pairs /= 2;
	/* Create the map (the signature args - key/value types - come from the stack) */
	azo_code_write_PUSH_IMMEDIATE (code, AZ_TYPE_UINT32, (const AZValue *) &n_pairs, node);
	ctx->n_stack += 1;
	azo_code_write_PUSH_IMMEDIATE (code, AZ_TYPE_UINT32, (const AZValue *) &key_type, node);
	ctx->n_stack += 1;
	azo_code_write_PUSH_IMMEDIATE (code, AZ_TYPE_UINT32, (const AZValue *) &val_type, node);
	ctx->n_stack += 1;
	azo_code_write_ic (code, NEW_MAP, node);
	ctx->n_stack -= 2;
	/* Each pair: eval key, eval value, insert */
	for (key = node->children; key; key = key->next) {
		const AZONode *val = key->next;
		azo_compiler_compile_expression (comp, ctx, key, src);
		if (key_type != AZ_TYPE_ANY) {
			azo_code_write_ic_u32 (code, AZO_TC_CONVERT_TYPE_EXACT, key_type, node);
		}
		azo_compiler_compile_expression (comp, ctx, val, src);
		if (val_type != AZ_TYPE_ANY) {
			azo_code_write_ic_u32 (code, AZO_TC_CONVERT_TYPE_EXACT, val_type, node);
		}
		/* [map, key, value] -> [map] */
		azo_code_write_ic (code, WRITE_MAP_ELEMENT, node);
		ctx->n_stack -= 2;
		key = key->next;
	}
	return 1;
}

static unsigned int
compile_set_literal (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src, unsigned int el_type)
{
	const AZONode *child;
	unsigned int size = 0;
	AZOCode *code = &ctx->frame->code;
	for (child = node->children; child; child = child->next) size += 1;
	/* Create new set (the signature arg - element type - is taken from the stack) */
	azo_code_write_PUSH_IMMEDIATE (code, AZ_TYPE_UINT32, (const AZValue *) &size, node);
	ctx->n_stack += 1;
	azo_code_write_PUSH_IMMEDIATE (code, AZ_TYPE_UINT32, (const AZValue *) &el_type, node);
	ctx->n_stack += 1;
	azo_code_write_ic (code, NEW_SET, node);
	ctx->n_stack -= 1;
	for (child = node->children; child; child = child->next) {
		azo_compiler_compile_expression (comp, ctx, child, src);
		if (el_type != AZ_TYPE_ANY) {
			azo_code_write_ic_u32 (code, AZO_TC_CONVERT_TYPE_EXACT, el_type, node);
		}
		azo_code_write_ic (code, WRITE_SET_ELEMENT, node);
		ctx->n_stack -= 1;
	}
	return 1;
}

static unsigned int
compile_test (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	AZOCode *code = &ctx->frame->code;
	AZONode *lhs = node->children;
	AZONode *rhs = lhs->next;
	if (!azo_compiler_compile_expression (comp, ctx, lhs, src)) return 0;
	
	/* RHS is either a class value (e.g. 'int32') or a type node (e.g. 'az.collection<int32>').
	 * For a type node, use immediate opcode; otherwise compile as class value. */
	if (rhs->term.type == AZO_TERM_TYPE) {
		/* Type node: use immediate opcode. The immediate test pushes a boolean
		 * but keeps the tested value, so drop the value below the boolean. */
		unsigned int rhs_type = rhs->type;
		if (node->term.subtype == AZO_TERM_TEST_IS) {
			azo_code_write_ic_u8_u32(code, AZO_TC_TYPE_IS_IMMEDIATE, 0, rhs_type, node);
		} else {
			azo_code_write_ic_u8_u32(code, AZO_TC_TYPE_IMPLEMENTS_IMMEDIATE, 0, rhs_type, node);
		}
		ctx->n_stack += 1;
		azo_code_write_REMOVE (code, 1, 1, node);
		ctx->n_stack -= 1;
	} else {
		/* Class value: compile and use TYPE_OF_CLASS */
		if (!azo_compiler_compile_expression (comp, ctx, rhs, src)) return 0;
		azo_code_write_ic_u8(code, AZO_TC_TYPE_OF_CLASS, 0, node);
		ctx->n_stack += 1;
		if (node->term.subtype == AZO_TERM_TEST_IS) {
			azo_code_write_TEST_TYPE (code, AZO_TC_TYPE_IS, 2, node);
		} else {
			azo_code_write_TEST_TYPE (code, AZO_TC_TYPE_IMPLEMENTS, 2, node);
		}
		azo_code_write_REMOVE (code, 1, 2, node);
		ctx->n_stack -= (2);
	}
	return 1;
}

static unsigned int
compile_cast (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	AZONode *type = node->children;
	AZONode *val = type->next;

	/* Fuse a literal 'as' a collection interface into a typed creation:
	 * {1,2,3} as array<int8> builds a ValueArray<int8>, {1,2,3} as set<int32> a
	 * HashSet<int32> and {1:2} as collection<int32> a HashMap<any,int32>, instead
	 * of an any collection followed by a failing interface cast. The target is
	 * either a plain interface (map/array/collection/set - any params) or a
	 * signature (collection<int32> - concrete params). */
	unsigned int head_type;
	unsigned int param0 = AZ_TYPE_ANY, param1 = AZ_TYPE_ANY;
	if (AZ_TYPE_IS_SIGNATURE (type->type)) {
		const AZSignature *sig = az_signature_from_type (type->type);
		head_type = sig->head_type;
		if (sig->n_params > 0) param0 = sig->params[0];
		if (sig->n_params > 1) param1 = sig->params[1];
	} else {
		head_type = type->type;
	}
	if (val->term.type == AZO_TERM_LITERAL_ARRAY) {
		if (head_type == AZ_TYPE_LIST) {
			if (!compile_array_literal (comp, ctx, val, src, param0)) return 0;
			/* Box the concrete typed array to the requested interface */
			azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_GET_INTERFACE_IMMEDIATE, type->type, node);
			return 1;
		}
		if (head_type == AZ_TYPE_COLLECTION) {
			/* An array literal as collection<V> is a list-backed collection */
			if (!compile_array_literal (comp, ctx, val, src, param0)) return 0;
			azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_GET_INTERFACE_IMMEDIATE, type->type, node);
			return 1;
		}
		if (head_type == AZ_TYPE_SET) {
			if (!compile_set_literal (comp, ctx, val, src, param0)) return 0;
			/* Box the concrete typed set to the requested interface */
			azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_GET_INTERFACE_IMMEDIATE, type->type, node);
			return 1;
		}
	}
	if (val->term.type == AZO_TERM_LITERAL_MAP) {
		if (head_type == AZ_TYPE_MAP) {
			if (!compile_map_literal (comp, ctx, val, src, param0, param1)) return 0;
			/* Box the concrete typed map to the requested interface */
			azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_GET_INTERFACE_IMMEDIATE, type->type, node);
			return 1;
		}
		if (head_type == AZ_TYPE_COLLECTION) {
			/* A map literal as collection<V> keeps any keys and the requested value type */
			if (!compile_map_literal (comp, ctx, val, src, AZ_TYPE_ANY, param0)) return 0;
			azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_GET_INTERFACE_IMMEDIATE, type->type, node);
			return 1;
		}
	}

	if (!azo_compiler_compile_expression (comp, ctx, val, src)) return 0;
	if (node->term.subtype == AZO_TERM_CAST_CONVERT) {
		if (node->term.flags & AZO_TERM_FLAG_EXACT) {
			azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_CONVERT_TYPE_EXACT, type->type, node);
		} else {
			azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_CONVERT_TYPE, type->type, node);
		}
	} else {
		azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_CAST, type->type, node);
	}
	return 1;
}

/* Emit code to save the interpreter flags and apply the computation mode delta
 * carried in node->term.flags. The saved flags go on the interpreter's flags
 * stack (not the data stack), so frame-relative variable offsets are unaffected. */
static void
compile_mode_flags_enter (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node)
{
	AZOCode *code = &ctx->frame->code;
	unsigned int mode_flags = node->term.flags;
	uint32_t or_mask = 0;
	uint32_t and_mask = ~0u;

	if (mode_flags & AZO_TERM_FLAG_FINITE) {
		and_mask &= ~AZO_INTR_NOT_FINITE_MASK;
	}
	if (mode_flags & AZO_TERM_FLAG_SATURATE) {
		or_mask |= AZO_INTR_CHANGE_OF_MAGNITUDE_MASK | AZO_INTR_INTEGER_OVERFLOW_MASK;
		and_mask &= ~AZO_INTR_FLAG_WRAP;
	}
	if (mode_flags & AZO_TERM_FLAG_WRAP) {
		or_mask |= AZO_INTR_CHANGE_OF_MAGNITUDE_MASK | AZO_INTR_INTEGER_OVERFLOW_MASK | AZO_INTR_FLAG_WRAP;
	}

	/* Push a flags handle (restored by rewind), then apply the new mode */
	azo_code_write_ic (code, AZO_TC_PUSH_FLAGS, node);
	ctx->n_stack += 1;
	uint32_t mask_ops[2] = { and_mask, or_mask };
	azo_code_write_ic_u32_u32 (code, AZO_TC_SET_FLAGS_MASK, mask_ops[0], mask_ops[1], node);
}

/* Emit code to restore the flags saved by compile_mode_flags_enter. */
static void
compile_mode_flags_leave (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node)
{
	AZOCode *code = &ctx->frame->code;
	azo_code_write_ic (code, AZO_TC_STORE_FLAGS, node);
	ctx->n_stack -= 1;
}

/* Compile rvalue expression (this, null, literal...) */

#define noDEBUG_PARENT_VAR

static unsigned int
compile_expression_rvalue (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	AZOCode *code = &ctx->frame->code;
	if (node->term.type == AZO_TERM_VARIABLE) {
		if (node->term.subtype == AZO_TERM_VARIABLE_LOCAL) {
			azo_code_write_ic_u32(&ctx->frame->code, AZO_TC_DUPLICATE_FRAME, node->var_idx, node);
			ctx->n_stack += 1;
		} else if (node->term.subtype == AZO_TERM_VARIABLE_VARARG_LEN) {
			/* vals.length: push the variadic extra count */
			azo_code_write_ic(&ctx->frame->code, AZO_TC_VA_LEN, node);
			ctx->n_stack += 1;
		} else if (node->term.subtype == AZO_TERM_VARIABLE_VARARG) {
			fprintf (stderr, "compile_expression_rvalue: variadic argument may only be indexed\n");
			return 0;
		} else if (node->term.subtype == AZO_TERM_VARIABLE_SHARED) {
			azo_code_write_PUSH_VALUE(code, node->var_idx, node);
			ctx->n_stack += 1;
		} else if (node->term.subtype == AZO_TERM_VARIABLE_CAPTURE) {
			azo_code_write_PUSH_CAPTURE(code, node->var_idx, node);
			ctx->n_stack += 1;
		} else if (node->term.subtype == AZO_TERM_VARIABLE_STATIC) {
			azo_code_write_PUSH_CAPTURE(code, ctx->frame->n_captures + node->var_idx, node);
			ctx->n_stack += 1;
		} else {
			fprintf (stderr, "compile_expression_rvalue: Invalid variable subtype %u\n", node->term.subtype);
			return 0;
		}
	} else if (node->term.type == AZO_TERM_CONSTANT) {
		if (!azo_compiler_compile_constant (comp, ctx, node, src)) return 0;
	} else if (node->term.type == AZO_TERM_KEYWORD) {
		fprintf (stderr, "compile_expression_rvalue: Unknown keyword subtype %u\n", node->term.subtype);
		return 0;
	} else if (node->term.type == AZO_TERM_FUNCTION) {
		if (!compile_function (comp, ctx, node, src)) return 0;
	} else if (node->term.type == AZO_TERM_FUNCTION_CALL) {
		if (!compile_function_call (comp, ctx, node, src, 0)) return 0;
	} else if (node->term.type == AZO_TERM_MEMBER_BLOCK) {
		if (!compile_member_block_ex (comp, ctx, node, src, 0)) return 0;
	} else if (node->term.type == AZO_TERM_LITERAL_ARRAY) {
		if (!compile_array_literal (comp, ctx, node, src, AZ_TYPE_ANY)) return 0;
	} else if (node->term.type == AZO_TERM_LITERAL_MAP) {
		if (!compile_map_literal (comp, ctx, node, src, AZ_TYPE_ANY, AZ_TYPE_ANY)) return 0;
		/* fixme: Do we allow operators here? (Lauris) */
	} else if (node->term.type == AZO_TERM_PREFIX) {
		if (!compile_prefix (comp, ctx, node, node->children, src)) return 0;
	} else if (node->term.type == AZO_TERM_SUFFIX) {
		if (!compile_suffix (comp, ctx, node, node->children, src, 0)) return 0;
	} else if (node->term.type == AZO_TERM_COMPARISON) {
		if (!azo_compiler_compile_comparison (comp, ctx, node->children, node->children->next, node, src, 11)) return 0;
	} else if (node->term.type == AZO_TERM_BINARY) {
		if (!azo_compiler_compile_arithmetic (comp, ctx, node->children, node->children->next, node, src)) return 0;
	} else if (node->term.type == AZO_TERM_TEST) {
		if (!compile_test (comp, ctx, node, src)) return 0;
	} else if (node->term.type == AZO_TERM_SELECT) {
		if (!compile_select (comp, ctx, node, src)) return 0;
	} else if (node->term.type == AZO_TERM_CAST) {
		if (!compile_cast (comp, ctx, node, src)) return 0;
	} else if (node->term.type == AZO_TERM_MODE_EXPRESSION) {
		compile_mode_flags_enter (comp, ctx, node);
		AZOCompilerContext lctx = *ctx;
		lctx.exception_mask = azo_compiler_mode_mask (lctx.exception_mask, node->term.flags);
		lctx.calc_mode = azo_compiler_mode_calc (node->term.flags);
		if (!azo_compiler_compile_expression (comp, &lctx, node->children, src)) return 0;
		/* The expression was tracked in lctx (the mode flags ops are in ctx) */
		ctx->n_stack = lctx.n_stack;
		/* [saved, value] -> [value, saved], then STORE_FLAGS pops [saved] */
		azo_code_write_EXCHANGE (code, 1, node);
		compile_mode_flags_leave (comp, ctx, node);
	} else {
		fprintf (stderr, "compile_expression_rvalue: Invalid expression type %u\n", node->term.type);
		return 0;
	}
	return 1;
}

static unsigned int
compile_array_reference (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *array_ref, const AZONode *idx, AZOSource *src)
{
	AZOCode *code = &ctx->frame->code;
	/* A variadic tail is indexed directly from the frame extras (VA_ELEMENT),
	 * not through the list interface */
	if (array_ref->term.type == AZO_TERM_VARIABLE && array_ref->term.subtype == AZO_TERM_VARIABLE_VARARG) {
		azo_compiler_compile_expression (comp, ctx, idx, src);
		/* [idx] -> [value] */
		azo_code_write_ic (code, AZO_TC_VA_ELEMENT, array_ref);
		return 1;
	}
	azo_compiler_compile_expression (comp, ctx, array_ref, src);
	/* Dispatch by the base type: a known list uses the array op, anything else
	 * (known map or unknown) uses the map op which tries list then map at runtime */
	if (array_ref->type && (az_type_is_a (array_ref->type, AZ_TYPE_LIST) || az_type_is_a (array_ref->type, AZ_TYPE_VALUE_ARRAY))) {
		/* Known list: normalize to a list interface (a signatured array<int8> is still a
		 * value-array instance at run time, so it always needs the interface view) */
		azo_code_write_ic_u32 (code, AZO_TC_GET_INTERFACE_IMMEDIATE, AZ_TYPE_LIST, array_ref);
		azo_compiler_compile_expression (comp, ctx, idx, src);
		azo_code_write_ic (code, LOAD_ARRAY_ELEMENT, array_ref);
	} else {
		/* Known map or unknown: runtime dispatch */
		azo_compiler_compile_expression (comp, ctx, idx, src);
		azo_code_write_ic (code, LOAD_MAP_ELEMENT, array_ref);
	}
	/* Container, Value */
	azo_code_write_REMOVE (code, 1, 1, NULL);
	ctx->n_stack -= (1);
	return 1;
}

static unsigned int
compile_reference_lookup (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *expr, AZString *str)
{
	unsigned int property_not_null, not_active_obj, finished;
	AZOCode *code = &ctx->frame->code;

	/* InstanceA */
	azo_code_write_DUPLICATE (code, 0, expr);
	ctx->n_stack += 1;
	compile_PUSH_VALUE_const_string (comp, ctx, str, expr);
	/* InstanceA, InstanceA, String */
	azo_code_write_ic (code, AZO_TC_GET_PROPERTY, expr);
	ctx->n_stack -= 1;
	/* InstanceA, Value|null */
	azo_code_write_TEST_TYPE_IMMEDIATE (code, AZO_TC_TYPE_EQUALS_IMMEDIATE, 0, AZ_TYPE_NONE, expr);
	ctx->n_stack += 1;
	property_not_null = azo_code_write_JMP32 (code, JMP_32_IF_NOT, 0, expr);
	ctx->n_stack -= 1;

	/* InstanceA, null */
	azo_code_write_TEST_TYPE_IMMEDIATE (code, AZO_TC_TYPE_IMPLEMENTS_IMMEDIATE, 1, AZ_TYPE_ATTRIBUTE_DICT, expr);
	ctx->n_stack += 1;
	not_active_obj = azo_code_write_JMP32 (code, JMP_32_IF_NOT, 0, expr);
	ctx->n_stack -= 1;
	/* ActiveObj, null */
	azo_code_write_POP (code, 1, expr);
	ctx->n_stack -= (1);
	compile_PUSH_VALUE_const_string (comp, ctx, str, expr);
	/* ActiveObj, String */
	azo_code_write_GET_ATTRIBUTE (code, expr);
	ctx->n_stack -= 1;
	/* Value */
	finished = azo_code_write_JMP32 (code, JMP_32, 0, NULL);

	azo_code_update_JMP32 (code, property_not_null);
	azo_code_update_JMP32 (code, not_active_obj);
	/* InstanceA, Value */
	azo_code_write_REMOVE (code, 1, 1, NULL);
	ctx->n_stack -= (1);
	/* Value */
	ctx->n_stack += 1;
	azo_code_update_JMP32 (code, finished);
	return 1;
}

static unsigned int
compile_variable_reference (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, unsigned int type, AZOSource *src)
{
	AZOCode *code = &ctx->frame->code;
	AZONode *left = node->children;
	AZONode *right = left->next;
	if (!azo_compiler_compile_expression (comp, ctx, left, src)) return 0;
	if (type == AZO_TERM_REFERENCE_PROPERTY) {
		compile_PUSH_VALUE_const_string (comp, ctx, right->value.v.string, node);
		azo_code_write_ic (code, AZO_TC_GET_PROPERTY, node);
		ctx->n_stack -= 1;
	} else if (type == AZO_TERM_REFERENCE_ATTRIBUTE) {
		compile_PUSH_VALUE_const_string (comp, ctx, right->value.v.string, node);
		azo_code_write_GET_ATTRIBUTE (code, node);
		ctx->n_stack -= 1;
	} else if (type == AZO_TERM_REFERENCE_PROPERTY_OR_ATTRIBUTE) {
		/* inst */
		azo_code_write_DUPLICATE (code, 0, node);
		ctx->n_stack += 1;
		compile_PUSH_VALUE_const_string (comp, ctx, right->value.v.string, node);
		/* inst, inst, name */
		azo_code_write_ic (code, AZO_TC_GET_PROPERTY, node);
		ctx->n_stack -= 1;
		/* inst, value|null */
		azo_code_write_TEST_TYPE_IMMEDIATE (code, AZO_TC_TYPE_EQUALS_IMMEDIATE, 0, AZ_TYPE_NONE, node);
		ctx->n_stack += 1;
		unsigned int property_not_null = azo_code_write_JMP32 (code, JMP_32_IF_NOT, 0, node);
		ctx->n_stack -= 1;

		/* inst, null */
		azo_code_write_TEST_TYPE_IMMEDIATE (code, AZO_TC_TYPE_IMPLEMENTS_IMMEDIATE, 1, AZ_TYPE_ATTRIBUTE_DICT, node);
		ctx->n_stack += 1;
		unsigned int not_active_obj = azo_code_write_JMP32 (code, JMP_32_IF_NOT, 0, node);
		ctx->n_stack -= 1;
		/* inst, null */
		azo_code_write_POP (code, 1, node);
		ctx->n_stack -= (1);
		compile_PUSH_VALUE_const_string (comp, ctx, right->value.v.string, node);
		/* inst, name */
		azo_code_write_GET_ATTRIBUTE (code, node);
		ctx->n_stack -= 1;
		/* Value */
		unsigned int finished = azo_code_write_JMP32 (code, JMP_32, 0, NULL);

		azo_code_update_JMP32 (code, property_not_null);
		azo_code_update_JMP32 (code, not_active_obj);
		/* inst, value|null (one element deeper than the attribute path above) */
		ctx->n_stack += 1;
		azo_code_write_REMOVE (code, 1, 1, NULL);
		ctx->n_stack -= (1);
		/* value */
		azo_code_update_JMP32 (code, finished);
	} else {
		fprintf (stderr, "azo_compiler_compile_expression: Unknown reference subtype %u\n", node->term.subtype);
		return 0;
	}
	return 1;
}

/* Compile lvalue expression (i.e. reference) */

static unsigned int
compile_expression_lvalue (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	if (node->term.type == AZO_TERM_REFERENCE) {
		/* LValue types */
		if (!compile_variable_reference (comp, ctx, node, node->term.subtype, src)) return 0;
	} else if (node->term.type == AZO_TERM_ARRAY_ELEMENT) {
		if (!compile_array_reference (comp, ctx, node->children, node->children->next, src)) return 0;
	} else {
		fprintf (stderr, "compile_expression_lvalue: Invalid expression type %u\n", node->term.type);
		return 0;
	}
	return 1;
}

unsigned int
azo_compiler_compile_expression (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	if (node->term.type == AZO_TERM_REFERENCE) {
		/* LValue types */
		if (!compile_expression_lvalue (comp, ctx, node, src)) return 0;
	} else if (node->term.type == AZO_TERM_ARRAY_ELEMENT) {
		if (!compile_expression_lvalue (comp, ctx, node, src)) return 0;
	} else {
		/* RValue types */
		if (!compile_expression_rvalue (comp, ctx, node, src)) return 0;
	}
	return 1;
}

void
compile_assign_check(AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *rhs, unsigned int lhs_type)
{
	if (lhs_type && AZ_TYPE_IS_INTERFACE (lhs_type)) {
		/* Interface-typed variables hold only interface values: convert the source
		 * (resolve interface + autobox) unless it already is a normalized interface
		 * value of the target type family - the same interface or a sub-interface
		 * of it, whose impl is directly usable as the target. GET_INTERFACE throws
		 * INVALID_TYPE if the value cannot be viewed as the interface */
		if (!AZ_TYPE_IS_INTERFACE (rhs->type) || !az_type_is_a (rhs->type, lhs_type)) {
			azo_code_write_ic_u32 (&ctx->frame->code, AZO_TC_GET_INTERFACE_IMMEDIATE, lhs_type, rhs);
		}
	} else if (lhs_type && AZ_TYPE_IS_ARITHMETIC (lhs_type)) {
		/* Arithmetic assignment is a conversion (a = (TYPE_OF(a)) b): the conversion
		 * itself checks type and magnitude at runtime, so no separate assignability
		 * check is emitted. Primitive types are final and not mutually assignable,
		 * so the only statically certain no-conversion case is an exact type match;
		 * a statically rejected source (e.g. boolean to int32) is left out entirely */
		if ((rhs->type != lhs_type) && (azo_type_assignment_classify_source (rhs, lhs_type) != AZO_ASSIGN_REJECT)) {
			azo_code_write_ic_u32 (&ctx->frame->code, AZO_TC_CONVERT_TYPE_ASSIGN, lhs_type, rhs);
		}
	} else if (lhs_type && (azo_type_assignment_classify_source (rhs, lhs_type) == AZO_ASSIGN_CHECK)) {
		azo_code_write_ic_u32_u32 (&ctx->frame->code, AZO_TC_EXCEPTION_IF_NOT_ASSIGNABLE_IMMEDIATE, 0, lhs_type, rhs);
	}
}

static unsigned int
compile_assign (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *left, const AZONode *right, AZOSource *src)
{
	LValue lval;
	/* Push necessary components (instance+key or array+index) */
	if (!compile_lvalue (comp, ctx, left, src, &lval, 0)) return 0;
	/* Push value */
	if (!azo_compiler_compile_expression (comp, ctx, right, src)) return 0;
	/* Runtime type check for statically-unprovable variable assignments */
	if (left->term.type == AZO_TERM_VARIABLE) {
		compile_assign_check(comp, ctx, right, left->type);
	}
	/* Actual assignment */
	/* A non-static lambda assigned to a property stores a member function: the
	 * parser wraps its body in a member block (this is the target), so the closure
	 * signature has no receiver; SET_MEMBER_PROPERTY adapts it to the property's
	 * member signature at runtime (or rejects if neither form matches) */
	unsigned int member_lambda = (right->term.type == AZO_TERM_FUNCTION) && (right->term.subtype == AZO_TERM_LAMBDA) && !(right->term.flags & AZO_TERM_FLAG_STATIC);
	if (!compile_assign_to_lvalue (comp, ctx, &lval, left, member_lambda)) return 0;
	return 1;
}

static unsigned int
compile_silent_statement (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	switch (node->term.type) {
	case AZO_TERM_EMPTY:
		break;
	case AZO_TERM_STATEMENT_GROUP:
		// fixme: Should we be more pedantic here?
		if (!compile_sentences (comp, ctx, node->children, src)) return 0;
		break;
	case AZO_TERM_ASSIGN:
		if (!compile_assign (comp, ctx, node->children, node->children->next, src)) return 0;
		break;
	case AZO_TERM_FUNCTION_CALL:
		if (!compile_function_call (comp, ctx, node, src, 1)) return 0;
		break;
	case AZO_TERM_MEMBER_BLOCK:
		if (!compile_member_block_ex (comp, ctx, node, src, 1)) return 0;
		break;
	case AZO_TERM_SUFFIX:
		if (!compile_suffix (comp, ctx, node, node->children, src, 1)) return 0;
		break;
	case AZO_TERM_PREFIX:
		if (!compile_prefix_arithmetic (comp, ctx, node, node->children, src, 1)) return 0;
		break;
	default:
		fprintf (stderr, "compile_silent_statement: invalid expression type %u\n", node->term.type);
		return 0;
	}
	return 1;
}

static unsigned int
compile_single_declaration (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src, unsigned int type)
{
	AZOCode *code = &ctx->frame->code;
	AZONode *name, *value;
	name = node->children;
	value = name->next;
	if (name->term.type == AZO_TERM_VARIABLE) {
		unsigned int dflags = (name->term.flags & AZO_VARIABLE_FLAG_WEAK) ? AZO_DATABLOCK_FLAG_WEAK : 0;
		if (name->term.subtype == AZO_TERM_VARIABLE_STATIC) {
			unsigned int pos = ctx->frame->n_captures + name->var_idx;
			/* Lazy init: skip if static datablock entry is already set */
			unsigned int jmp = azo_code_write_JMP_IF_SET32 (code, AZO_TC_JMP_IF_CAPTURE_SET, pos, node);
			if (value) {
				if (!azo_compiler_compile_expression (comp, ctx, value, src)) return 0;
				compile_assign_check(comp, ctx, value, type);
			} else {
				/* fixme: Implement runtime (or at least compile-time) type */
				azo_code_write_PUSH_EMPTY (code, type, node);
				ctx->n_stack += 1;
			}
			/* [value] -> store into static datablock */
			azo_code_write_STORE_CAPTURE (code, pos, dflags, node);
			ctx->n_stack -= 1;
			azo_code_update_JMP32 (code, jmp);
			return 1;
		} else if (name->term.subtype == AZO_TERM_VARIABLE_SHARED) {
			unsigned int pos = name->var_idx;
			/* Lazy init: skip if shared datablock entry is already set */
			unsigned int jmp = azo_code_write_JMP_IF_SET32 (code, AZO_TC_JMP_IF_SHARED_SET, pos, node);
			if (value) {
				if (!azo_compiler_compile_expression (comp, ctx, value, src)) return 0;
				compile_assign_check(comp, ctx, value, type);
			} else {
				/* fixme: Implement runtime (or at least compile-time) type */
				azo_code_write_PUSH_EMPTY (code, type, node);
				ctx->n_stack += 1;
			}
			/* [value] -> store into shared datablock */
			azo_code_write_STORE_VALUE (code, pos, dflags, node);
			ctx->n_stack -= 1;
			azo_code_update_JMP32 (code, jmp);
			return 1;
		}
	}
	/* Local: the value is stored into the reserved frame slot */
	if (value) {
		if (!azo_compiler_compile_expression (comp, ctx, value, src)) return 0;
		compile_assign_check(comp, ctx, value, type);
	} else {
		/* fixme: Implement runtime (or at least compile-time) type */
		azo_code_write_PUSH_EMPTY (code, type, node);
		ctx->n_stack += 1;
		//azo_compiler_write_PUSH_EMPTY (comp, type);
	}
	/* [value] -> slot, [old] is discarded */
	azo_code_write_ic_u32 (code, AZO_TC_EXCHANGE_FRAME, name->var_idx, node);
	azo_code_write_POP (code, 1, node);
	ctx->n_stack -= (1);
	return 1;
}

static unsigned int
compile_declaration (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	AZONode *type, *child;
	type = node->children;

	if (type->term.type != AZO_TERM_TYPE) {
		fprintf (stderr, "compile_declaration: Type is not resolved (%u/%u)\n", type->term.type, type->term.subtype);
		return 0;
	}

	for (child = type->next; child; child = child->next) {
		if (!compile_single_declaration (comp, ctx, child, src, type->type)) return 0;
	}
	return 1;
}

static unsigned int
compile_step_statement (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	if (node->term.type == AZO_TERM_DECLARATION_LIST) {
		if (!compile_declaration (comp, ctx, node, src)) return 0;
	} else {
		if (!compile_silent_statement (comp, ctx, node, src)) return 0;
	}
	return 1;
}

#define noDEBUG_STATEMENT

static unsigned int
compile_throw_arg (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	if (node->term.type == AZO_TERM_EMPTY) {
		azo_code_write_PUSH_IMMEDIATE (&ctx->frame->code, AZ_TYPE_NONE, NULL, node);
		ctx->n_stack += 1;
		return 1;
	}
	return azo_compiler_compile_expression(comp, ctx, node, src);
}

static unsigned int
compile_throw (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	AZOCode *code = &ctx->frame->code;
	const AZONode *typecode = node->children;
	if ((typecode->term.type == AZO_TERM_CONSTANT) && typecode->next) {
		/* Constructor form: [typecode, message, payload] (the category mask
		 * is looked up from the registry at throw time) */
		if (!compile_throw_arg (comp, ctx, typecode->next, src)) return 0;
		if (!compile_throw_arg (comp, ctx, typecode->next->next, src)) return 0;
		azo_code_write_ic_u32 (code, AZO_TC_THROW, typecode->value.v.uint32_v, node);
		ctx->n_stack -= 2;
		return 1;
	}
	/* General form (throw e): evaluate the value, check it is an exception
	 * and invoke throw() on it - the interpreter unwinds on the pending
	 * exception after the invoke */
	if (!azo_compiler_compile_expression(comp, ctx, typecode, src)) return 0;
	azo_code_write_ic_u32_u32(code, AZO_TC_EXCEPTION_IF_TYPE_IS_NOT, 0, azo_exception_get_type(), node);
	compile_PUSH_VALUE_const(comp, ctx, AZ_IMPL_FROM_TYPE(AZ_TYPE_FUNCTION_VALUE), (const AZValue *) azo_exception_get_throw_function(), node);
	azo_code_write_ic_u32(code, AZO_TC_EXCHANGE, 1, node);
	azo_code_write_ic_u8(code, AZO_TC_INVOKE, 1, node);
	ctx->n_stack -= (1);
	azo_code_write_ic_u32(code, AZO_TC_POP, 1, node);
	ctx->n_stack -= (1);
	return 1;
}

/*
 * try: push flags, then the catch handles in reverse order (the unwind scan is
 * top-down = declaration order); handle catch addresses are patched once the
 * clause bodies are compiled
 */
static unsigned int
compile_try (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	AZOCode *code = &ctx->frame->code;
	AZONode *body = node->children;
	unsigned int base = ctx->n_stack;
	unsigned int n_clauses = 0, n_handles = 0;
	for (AZONode *clause = body->next; clause; clause = clause->next) {
		AZONode *filters = clause->children->next;
		unsigned int n = 0;
		for (AZONode *f = filters->children; f; f = f->next) n++;
		n_handles += (n) ? n : 1;
		n_clauses++;
	}
	AZOCatchHandle *handles = (AZOCatchHandle *) malloc (n_handles * sizeof (AZOCatchHandle));
	unsigned int *hclause = (unsigned int *) malloc (n_handles * sizeof (unsigned int));
	unsigned int *hdidx = (unsigned int *) malloc (n_handles * sizeof (unsigned int));
	unsigned int ci = 0, hi = 0;
	for (AZONode *clause = body->next; clause; clause = clause->next, ci++) {
		AZONode *filters = clause->children->next;
		if (!filters->children) {
			hclause[hi] = ci;
			handles[hi] = (AZOCatchHandle) { 0, 0, ~0ULL };
			hi++;
		} else {
			for (AZONode *f = filters->children; f; f = f->next, hi++) {
				hclause[hi] = ci;
				handles[hi] = (f->type == AZ_TYPE_UINT64)
					? (AZOCatchHandle) { 0, 0, f->value.v.uint64_v }
					: (AZOCatchHandle) { 0, f->value.v.uint32_v, 0 };
			}
		}
	}
	/* Push the sentinel (binding position, read by the unwind to deliver the
	 * exception into the reserved binding slot), then the handles in reverse
	 * declaration order; flags are restored from flags handles during unwind */
	uint32_t bind_pos = node->var_idx;
	azo_code_write_PUSH_IMMEDIATE (code, AZ_TYPE_UINT32, (const AZValue *) &bind_pos, node);
	ctx->n_stack += 1;
	for (unsigned int i = n_handles; i-- > 0; ) {
		hdidx[i] = azo_code_write_instance (code, AZ_IMPL_FROM_TYPE (azo_catch_handle_get_type ()), &handles[i]);
		azo_code_write_PUSH_VALUE (code, ctx->frame->n_shared + hdidx[i], body);
		ctx->n_stack += 1;
	}
	/* Try body (its block manages its own locals) */
	unsigned int *to_end = (unsigned int *) malloc ((n_clauses + 1) * sizeof (unsigned int));
	unsigned int n_jumps = 0;
	unsigned int result = compile_block (comp, ctx, body, src);
	if (!result) goto cleanup;
	/* Normal exit: discard the flags word and handles (nested blocks have
	 * restored their own flags) */
	azo_code_write_POP (code, n_handles + 1, body);
	ctx->n_stack -= (n_handles + 1);
	ctx->n_stack = base;
	to_end[n_jumps++] = azo_code_write_JMP32 (code, JMP_32, 0, NULL);
	/* Catch bodies in declaration order; the exception value occupies the binding slot */
	ci = 0;
	for (AZONode *clause = body->next; clause; clause = clause->next, ci++) {
		unsigned int catch_ip = code->bc_len;
		for (unsigned int i = 0; i < n_handles; i++) {
			if (hclause[i] == ci) ((AZOCatchHandle *) &code->data[hdidx[i]].v)->ip = catch_ip;
		}
		/* The exception is delivered into the binding slot, not pushed */
		ctx->n_stack = base;
		result = compile_block (comp, ctx, clause->children->next->next, src);
		if (!result) goto cleanup;
		ctx->n_stack = base;
		to_end[n_jumps++] = azo_code_write_JMP32 (code, JMP_32, 0, NULL);
	}
	for (unsigned int i = 0; i < n_jumps; i++) azo_code_update_JMP32 (code, to_end[i]);
cleanup:
	free (handles);
	free (hclause);
	free (hdidx);
	free (to_end);
	return result;
}

static unsigned int
compile_statement (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	AZOCode *code = &ctx->frame->code;
	if (AZO_NODE_IS(node, AZO_TERM_KEYWORD, AZO_KEYWORD_RETURN)) {
		if (node->children) {
			// fixme: Why it was rvalue here?
			// if (!compile_expression_rvalue (comp, expr->children, src)) return 0;
			if (!azo_compiler_compile_expression(comp, ctx, node->children, src)) return 0;
			/* A return value of a narrower arithmetic type has to be widened to the
			 * declared return type (the resolver only converts constant return values,
			 * and a folded value would otherwise be returned raw, leaving the high bytes
			 * of the destination undefined). Widening-only: a wider value keeps its
			 * natural type, matching the resolver's conditional conversion. */
			unsigned int ret_type = AZ_SIGNATURE_RET_TYPE(ctx->frame->signature);
			if (ret_type && node->children->type && (node->children->type != ret_type)
				&& azo_type_is_magnitude_safe (ret_type, node->children->type)) {
				azo_code_write_ic_u32 (code, AZO_TC_CONVERT_TYPE_ASSIGN, ret_type, node->children);
			}
			azo_code_write_ic (code, AZO_TC_RETURN_VALUE, node);
			ctx->n_stack -= 1;
		} else {
			azo_code_write_ic (code, AZO_TC_RETURN, node);
		}
		return 1;
	} else if (AZO_NODE_IS(node, AZO_TERM_KEYWORD, AZO_KEYWORD_THROW)) {
		return compile_throw (comp, ctx, node, src);
	} else if (AZO_NODE_IS(node, AZO_TERM_KEYWORD, AZO_KEYWORD_TRY)) {
		return compile_try (comp, ctx, node, src);
	} else if (AZO_NODE_IS(node, AZO_TERM_KEYWORD, AZO_KEYWORD_BREAK)) {
		/* Rewind to the cycle-body baseline, then chain the jump (patched at cycle end) */
		if (ctx->n_stack > *ctx->cycle_body_base) azo_code_write_REWIND (code, ctx->n_stack - *ctx->cycle_body_base, node);
		*ctx->break_chain = azo_code_write_JMP32 (code, JMP_32, *ctx->break_chain, node);
		return 1;
	} else if (AZO_NODE_IS(node, AZO_TERM_KEYWORD, AZO_KEYWORD_CONTINUE)) {
		if (ctx->n_stack > *ctx->cycle_body_base) azo_code_write_REWIND (code, ctx->n_stack - *ctx->cycle_body_base, node);
		*ctx->continue_chain = azo_code_write_JMP32 (code, JMP_32, *ctx->continue_chain, node);
		return 1;
	} else if (AZO_NODE_IS(node, AZO_TERM_KEYWORD, AZO_KEYWORD_DEBUG)) {
		comp->debug = 1;
		return 1;
	} else {
		if (!compile_step_statement (comp, ctx, node, src)) return 0;
	}
	return 1;
}

static unsigned int
compile_block (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	AZOCode *code = &ctx->frame->code;
	AZONode *child = node->children;

	if (node->term.flags & AZO_TERM_FLAG_MODE_MASK) {
		compile_mode_flags_enter (comp, ctx, node);
		AZOCompilerContext lctx = *ctx;
		lctx.exception_mask = azo_compiler_mode_mask (lctx.exception_mask, node->term.flags);
		lctx.calc_mode = azo_compiler_mode_calc (node->term.flags);
		unsigned int result = compile_sentences(comp, &lctx, child, src);
		/* Pop everything the block added to the data stack (the rewind happens
		 * inside the block's own flow; the outer tracking is unaffected) */
		if (lctx.n_stack > ctx->n_stack) {
			azo_code_write_REWIND(code, lctx.n_stack - ctx->n_stack, node);
		}
		/* Release the scope's reserved local slots */
		if (ctx->frame->max_n_locals > node->var_idx) {
			azo_code_write_CLEAR_FRAME (code, node->var_idx, ctx->frame->max_n_locals - node->var_idx, node);
		}
		compile_mode_flags_leave (comp, ctx, node);
		return result;
	} else if (node->term.subtype == AZO_TERM_BLOCK_DEFER) {
		unsigned int to_end = azo_code_write_JMP32(code, JMP_32, 0, NULL);
		unsigned int blk_start = code->bc_len;
		AZOCompilerContext lctx = *ctx;
		unsigned int result = compile_sentences(comp, &lctx, child, src);
		/* No need to end with return because we interpret until len */
		/* Pop everything the block added to the data stack (the rewind happens
		 * inside the block's own flow; the outer tracking is unaffected) */
		if (lctx.n_stack > ctx->n_stack) {
			azo_code_write_REWIND(code, lctx.n_stack - ctx->n_stack, node);
		}
		/* Release the scope's reserved local slots */
		if (ctx->frame->max_n_locals > node->var_idx) {
			azo_code_write_CLEAR_FRAME (code, node->var_idx, ctx->frame->max_n_locals - node->var_idx, node);
		}
		unsigned int len = code->bc_len - blk_start;
		azo_code_update_JMP32 (code, to_end);
		AZODeferHandle defer = {
			.ip = blk_start,
			.len = len
		};
		compile_PUSH_VALUE_const(comp, ctx, AZ_IMPL_FROM_TYPE(AZO_TYPE_DEFER_HANDLE), (const AZValue *) &defer, node);
		return result;
	} else {
		AZOCompilerContext lctx = *ctx;
		unsigned int result = compile_sentences(comp, &lctx, child, src);
		/* Pop everything the block added to the data stack (the rewind happens
		 * inside the block's own flow; the outer tracking is unaffected) */
		if (lctx.n_stack > ctx->n_stack) {
			azo_code_write_REWIND(code, lctx.n_stack - ctx->n_stack, node);
		}
		/* Release the scope's reserved local slots */
		if (ctx->frame->max_n_locals > node->var_idx) {
			azo_code_write_CLEAR_FRAME (code, node->var_idx, ctx->frame->max_n_locals - node->var_idx, node);
		}
		return result;
	}
}

static int
compile_member_block_ex(AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src, unsigned int discard)
{
	AZOCode *code = &ctx->frame->code;
	AZONode *this_node = node->children;
	AZONode *block = this_node->next;
	AZOCompilerContext lctx = *ctx;
	unsigned int this_is_variable = 0;
	if (this_node->term.type == AZO_TERM_VARIABLE) {
		/* Known variable types, refer directly to these */
		this_is_variable = 1;
		switch (this_node->term.subtype) {
			case AZO_TERM_VARIABLE_LOCAL:
				lctx.this_variant = AZO_COMPILER_THIS_IS_STACK;
				lctx.this_var_pos = this_node->var_idx;
				break;
			case AZO_TERM_VARIABLE_SHARED:
				lctx.this_variant = AZO_COMPILER_THIS_IS_SHARED;
				lctx.this_static_pos = this_node->var_idx;
				break;
			case AZO_TERM_VARIABLE_CAPTURE:
				lctx.this_variant = AZO_COMPILER_THIS_IS_CAPTURE;
				lctx.this_capture_pos = this_node->var_idx;
				break;
			default:
				fprintf(stderr, "compile_member_block: Unknown variable type\n");
				return 0;
		}
	} else {
		/* Local 'this' was not resolved, it has reserved local variable spot */
		lctx.this_variant = AZO_COMPILER_THIS_IS_STACK;
		lctx.this_var_pos = node->var_idx;
		if (!azo_compiler_compile_expression(comp, ctx, this_node, src)) return 0;
		/* Store the object into its reserved frame slot (valid inside expressions,
		 * where the stack top is above the frame variables) */
		azo_code_write_ic_u32 (code, AZO_TC_EXCHANGE_FRAME, node->var_idx, node);
		azo_code_write_POP (code, 1, node);
		ctx->n_stack -= (1);
	}
	/* The block child manages its own scope/stack */
	if (!compile_block(comp, &lctx, block, src)) return 0;
	if (discard) {
		/* Sentence: pop the evaluated this value if any */
		if (lctx.n_stack > ctx->n_stack) {
			azo_code_write_POP (code, lctx.n_stack - ctx->n_stack, node);
		}
	} else {
		/* Expression: yield the head value (from its slot for an evaluated head,
		 * the variable itself otherwise) */
		if (!compile_this(comp, &lctx, node, src)) return 0;
		/* The block and yield were tracked in lctx */
		ctx->n_stack = lctx.n_stack;
	}
	return 1;
}

static int
compile_member_block(AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	return compile_member_block_ex(comp, ctx, node, src, 1);
}

#define noDEBUG_FOR

static unsigned int
compile_cycle (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node,
	const AZONode *init, const AZONode *test_at_begin, const AZONode *test_at_end, const AZONode *step, const AZONode *content,
	AZOSource *src)
{
	unsigned int cycle_begin, cycle_end;
	AZOCode *code = &ctx->frame->code;

	unsigned int n_stack = ctx->n_stack;
	/* Chain heads are local; the context points at them so nested blocks
	 * (which copy the context) still chain into this cycle */
	unsigned int break_chain = 0, continue_chain = 0;
	unsigned int *saved_break_chain = ctx->break_chain;
	unsigned int *saved_continue_chain = ctx->continue_chain;
	unsigned int *saved_body_base = ctx->cycle_body_base;
	unsigned int body_base = 0;
	ctx->break_chain = &break_chain;
	ctx->continue_chain = &continue_chain;
	ctx->cycle_body_base = &body_base;
	/* Initialization */
	if (init) compile_step_statement (comp, ctx, init, src);
	/* Cycle start */
	cycle_begin = azo_frame_get_current_ip (ctx->frame);
	/* Test condition */
	if (test_at_begin) {
		if (!azo_code_compile_expression_and_type_check(comp, ctx, test_at_begin, 0, AZ_TYPE_BOOLEAN, src)) return 0;
		/* Jump out of cycle if condition was FALSE */
		cycle_end = azo_code_write_JMP32 (code, JMP_32_IF_NOT, 0, NULL);
		ctx->n_stack -= 1;
	}
	/* Cycle content; break/continue rewind to this baseline */
	body_base = ctx->n_stack;
	compile_sentence (comp, ctx, content, src);
	/* continue jumps here: before the step (for/do), or the test (while) */
	unsigned int continue_target = (step || test_at_end) ? azo_frame_get_current_ip (ctx->frame) : cycle_begin;
	compiler_update_jmp_chain(comp, ctx, *ctx->continue_chain);
	/* Step */
	if (step) compile_silent_statement(comp, ctx, step, src);
	if (test_at_end) {
		if (!azo_code_compile_expression_and_type_check(comp, ctx, test_at_end, 0, AZ_TYPE_BOOLEAN, src)) return 0;
		/* Jump back if condition is true */
		azo_code_write_JMP32 (code, JMP_32_IF, cycle_begin, NULL);
		ctx->n_stack -= 1;
	} else {
		/* Unconditionally jump back */
		azo_code_write_JMP32 (code, JMP_32, cycle_begin, NULL);
	}
	if (test_at_begin) {
		azo_code_update_JMP32 (code, cycle_end);
	}
	/* break jumps here: after the back-jump */
	compiler_update_jmp_chain(comp, ctx, *ctx->break_chain);
	ctx->break_chain = saved_break_chain;
	ctx->continue_chain = saved_continue_chain;
	ctx->cycle_body_base = saved_body_base;
	if (ctx->n_stack > n_stack) {
		azo_code_write_POP (code, ctx->n_stack - n_stack, node);
		ctx->n_stack -= (ctx->n_stack - n_stack);
		ctx->n_stack = n_stack;
	}
	return 1;
}

/*
 * FOR
 *   + init
 *   + condition
 *   + step
 *   + content
 */

/* Iteration for (type x : collection) content
 * The node has three children: the loop-variable declaration, the iterable
 * expression and the body. The collection is kept on the stack together with
 * the opaque iterator for the whole cycle; each pass gets the element, stores
 * it into the loop variable slot, runs the body and advances the iterator */
static unsigned int
compile_iteration_for (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *expr, AZOSource *src)
{
	AZOCode *code = &ctx->frame->code;
	unsigned int n_stack = ctx->n_stack;
	unsigned int break_chain = 0, continue_chain = 0;
	unsigned int *saved_break_chain = ctx->break_chain;
	unsigned int *saved_continue_chain = ctx->continue_chain;
	unsigned int *saved_body_base = ctx->cycle_body_base;
	unsigned int body_base = 0;
	ctx->break_chain = &break_chain;
	ctx->continue_chain = &continue_chain;
	ctx->cycle_body_base = &body_base;

	AZONode *decl = expr->children;
	AZONode *iterable = decl->next;
	AZONode *content = iterable->next;
	/* The single loop-variable declaration: TYPE, then DECLARATION with the name */
	AZONode *type = decl->children;
	AZONode *single = type->next;
	AZONode *name = single->children;
	unsigned int loop_type = name->type;
	unsigned int loop_pos = name->var_idx;
	/* The loop variable slot is declared by the declaration - declare it (a
	 * pure declaration pushes NONE into the slot) */
	if (!compile_declaration (comp, ctx, decl, src)) return 0;
	/* Push the iterable */
	if (!azo_compiler_compile_expression (comp, ctx, iterable, src)) return 0;
	/* [collection] -> [collection, iterator, has] */
	azo_code_write_ic (code, AZO_TC_GET_ITERATOR, iterable);
	ctx->n_stack += 2;
	/* Skip the cycle entirely if the collection is empty */
	unsigned int cycle_end = azo_code_write_JMP32 (code, JMP_32_IF_NOT, 0, iterable);
	ctx->n_stack -= 1;
	/* Cycle start: [collection, iterator] */
	unsigned int cycle_begin = azo_frame_get_current_ip (ctx->frame);
	/* [collection, iterator] -> [collection, iterator, element] */
	azo_code_write_ic (code, AZO_TC_GET_ITERATOR_ELEMENT, iterable);
	ctx->n_stack += 1;
	/* Convert the element to the loop variable type and store into its slot */
	if (loop_type && AZ_TYPE_IS_INTERFACE (loop_type)) {
		azo_code_write_ic_u32 (code, AZO_TC_GET_INTERFACE_IMMEDIATE, loop_type, name);
	} else if (loop_type && AZ_TYPE_IS_ARITHMETIC (loop_type)) {
		azo_code_write_ic_u32 (code, AZO_TC_CONVERT_TYPE_ASSIGN, loop_type, name);
	} else if (loop_type && (azo_type_assignment_classify (loop_type, 0) == AZO_ASSIGN_CHECK)) {
		azo_code_write_ic_u32_u32 (code, AZO_TC_EXCEPTION_IF_NOT_ASSIGNABLE_IMMEDIATE, 0, loop_type, name);
	}
	/* Store into the frame slot, discarding the previous (declaration) value */
	azo_code_write_ic_u32 (code, AZO_TC_EXCHANGE_FRAME, loop_pos, name);
	azo_code_write_POP (code, 1, name);
	ctx->n_stack -= 1;
	/* Cycle content */
	body_base = ctx->n_stack;
	if (!compile_sentence (comp, ctx, content, src)) return 0;
	/* continue jumps here: advance the iterator */
	compiler_update_jmp_chain (comp, ctx, *ctx->continue_chain);
	/* [collection, iterator] -> [collection, iterator, more] */
	azo_code_write_ic (code, AZO_TC_ITERATOR_NEXT, content);
	ctx->n_stack += 1;
	/* Jump back while elements remain */
	azo_code_write_JMP32 (code, JMP_32_IF, cycle_begin, NULL);
	ctx->n_stack -= 1;
	/* Cycle end: drop the collection and iterator */
	azo_code_update_JMP32 (code, cycle_end);
	compiler_update_jmp_chain (comp, ctx, *ctx->break_chain);
	azo_code_write_POP (code, 2, expr);
	ctx->n_stack -= 2;
	ctx->break_chain = saved_break_chain;
	ctx->continue_chain = saved_continue_chain;
	ctx->cycle_body_base = saved_body_base;
	if (ctx->n_stack > n_stack) {
		azo_code_write_POP (code, ctx->n_stack - n_stack, expr);
		ctx->n_stack = n_stack;
	}
	return 1;
}

static unsigned int
compile_for(AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *expr, AZOSource *src)
{
	/* The classic for has four children (init, cond, step, body), the iteration
	 * for has three (declaration, iterable, body) */
	if (!expr->children->next->next->next) {
		return compile_iteration_for (comp, ctx, expr, src);
	}
	AZONode *init, *test, *step, *content;
	init = expr->children;
	test = init->next;
	step = test->next;
	content = step->next;
	return compile_cycle(comp, ctx, expr, init, test, NULL, step, content, src);
}

/*
 * WHILE
 *   + condition
 *   + content
 */

static unsigned int
compile_while(AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *expr, AZOSource *src)
{
	AZONode *test, *content;
	test = expr->children;
	content = test->next;
	return compile_cycle(comp, ctx, expr, NULL, test, NULL, NULL, content, src);
}

/*
 * DO
 *  + condition
 *  + content
 */

static unsigned int
compile_do(AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *expr, AZOSource *src)
{
	AZONode *block = expr->children;
	AZONode *cond = block->next;
	return compile_cycle(comp, ctx, expr, NULL, NULL, cond, NULL, block, src);
}

/*
 * IF
 *   + condition
 *   + iftrue
 *   + iffalse
 */

static unsigned int
compile_select (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	AZONode *cond = node->children;
	AZONode *if_true = cond->next;
	AZONode *if_false = if_true->next;
	AZOCode *code = &ctx->frame->code;

	if (!azo_code_compile_expression_and_type_check(comp, ctx, cond, 0, AZ_TYPE_BOOLEAN, src)) return 0;
	unsigned int not_true = azo_code_write_JMP32(code, JMP_32_IF_NOT, 0, cond);
	ctx->n_stack -= 1;
	if (!azo_compiler_compile_expression (comp, ctx, if_true, src)) return 0;
	unsigned int end = azo_code_write_JMP32(code, JMP_32, 0, if_true);
	azo_code_update_JMP32 (code, not_true);
	if (!azo_compiler_compile_expression (comp, ctx, if_false, src)) return 0;
	azo_code_update_JMP32 (code, end);
	return 1;
}

static unsigned int
compile_if (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	AZONode *cond = node->children;
	AZONode *iftrue = cond->next;
	AZONode *iffalse = iftrue->next;
	AZOCode *code = &ctx->frame->code;

	if (!azo_code_compile_expression_and_type_check(comp, ctx, cond, 0, AZ_TYPE_BOOLEAN, src)) return 0;
	/* Jump conditionally to NOT TRUE statement */
	unsigned int not_true = azo_code_write_JMP32(code, JMP_32_IF_NOT, 0, cond);
	ctx->n_stack -= 1;
	/* TRUE sentence */
	compile_sentence (comp, ctx, iftrue, src);
	if (iffalse) {
		/* Jump to end if TRUE */
		unsigned int else_loc = azo_code_write_JMP32(code, JMP_32, 0, iftrue);
		/* Land here if FALSE */
		azo_code_update_JMP32 (code, not_true);
		compile_sentence (comp, ctx, iffalse, src);
		azo_code_update_JMP32 (code, else_loc);
	} else {
		/* Simply land here if FALSE */
		azo_code_update_JMP32 (code, not_true);
	}
	return 1;
}

/*
 * Sentence:
 *   Block
 *   Line
 *   for
 *   while
 *   if
 */

static unsigned int
compile_sentence (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	if (AZO_NODE_IS(node, AZO_TERM_MEMBER_BLOCK, 0)) {
		if (!compile_member_block(comp, ctx, node, src)) return 0;
	} else if (node->term.type == AZO_TERM_BLOCK) {
		if (!compile_block (comp, ctx, node, src)) return 0;
	} else if (AZO_NODE_IS(node, AZO_TERM_KEYWORD, AZO_KEYWORD_FOR)) {
		if (!compile_for (comp, ctx, node, src)) return 0;
	} else if (AZO_NODE_IS(node, AZO_TERM_KEYWORD, AZO_KEYWORD_WHILE)) {
		if (!compile_while (comp, ctx, node, src)) return 0;
	} else if (AZO_NODE_IS(node, AZO_TERM_KEYWORD, AZO_KEYWORD_DO)) {
		if (!compile_do (comp, ctx, node, src)) return 0;
	} else if (AZO_NODE_IS(node, AZO_TERM_KEYWORD, AZO_KEYWORD_IF)) {
		if (!compile_if (comp, ctx, node, src)) return 0;
	} else if (AZO_NODE_IS(node, AZO_TERM_KEYWORD, AZO_KEYWORD_DEBUG)) {
		if (node->value.impl) {
			assert(node->value.impl == AZ_IMPL_FROM_TYPE(AZ_TYPE_STRING));
			azo_compiler_write_DEBUG_STRING(comp, ctx, (const char *) node->value.v.string->str, node);
		}
		if (node->term.flags & AZO_TERM_DEBUG_INTERPRETER_STACK) {
			azo_compiler_write_DEBUG_STACK(comp, ctx, node);
		}
	} else {
		/* Line is the same as statement because semicolon is processed by parser */
		if (!compile_statement (comp, ctx, node, src)) return 0;
	}
	return 1;
}

/* 
 * Sentences:
 *   [Sentence...]
 */

  static unsigned int
compile_sentences (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *node, AZOSource *src)
{
	while (node) {
		if (!compile_sentence(comp, ctx, node, src)) return 0;
#if AZO_COMPILER_DEBUG_STACK
		/* Verify the runtime stack matches the compile-time model at the boundary */
		azo_code_write_DEBUG_CHECK_STACK (&ctx->frame->code, ctx->n_stack, node);
#endif
		node = node->next;
	}
	return 1;
}

/*
 * Program:
 *   Sentences
 */

static unsigned int
compile_program (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *expr, AZOSource *src)
{
	compile_sentences(comp, ctx, expr->children, src);
	return 1;
}

AZOProgram *
azo_compiler_compile (AZOCompiler *comp, AZOCompilerContext *ctx, AZONode *root, AZOSource *src)
{
	AZOProgram *prog;

	if (root->term.type == AZO_TERM_PROGRAM) {
		/* Programs are lists of sentences */
		if (!compile_program (comp, ctx, root, src)) return NULL;
	} else if (root->term.type == AZO_TERM_BLOCK) {
		/* Function bodies are blocks */
		if (!compile_sentence (comp, ctx, root, src)) return NULL;
	} else if (root->term.type == AZO_TERM_MEMBER_BLOCK) {
		/* Member lambda bodies are member blocks */
		if (!compile_sentence (comp, ctx, root, src)) return NULL;
	} else {
		fprintf (stderr, "azo_compiler_compile: Invalid expression type %u\n", root->term.type);
		return NULL;
	}
	prog = azo_program_new(comp->globals, ctx->frame, root, src);

	return prog;
}
