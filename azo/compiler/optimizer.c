#define __AZO_OPTIMIZER_C__

/*
* A languge implementation based on AZ
*
* Copyright (C) Lauris Kaplinski 2016
*/


#define debug_optimizer 0
#define debug_literals 0
#define debug_calculate 0
#define debug_references 0

typedef struct _AZOOptimizer AZOOptimizer;

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <assert.h>

#include <arikkei/arikkei-strlib.h>

#include <az/class.h>
#include <az/properties.h>
#include <az/complex.h>
#include <az/field.h>
#include <az/function.h>
#include <az/string.h>
#include <az/primitives.h>
#include <az/classes/attrib-dict.h>
#include <az/classes/value-array.h>
#include <az/collections/map.h>

#include <azo/keyword.h>
#include <azo/compiler/optimizer.h>
#include <azo/compiler/compiler.h>
#include <azo/compiler/variable.h>

#define noVERBOSE

#ifdef VERBOSE
static void
describe(const char *str, const AZString *s, const AZImplementation *impl, const AZValue *val)
{
	uint8_t b[256];
	const AZImplementation *content_impl;
	void *content_inst = az_value_get_inst(impl, val, &content_impl);
	az_instance_to_string(content_impl, content_inst, b, sizeof(b));
	fprintf(stderr, str, s->str, b);
}
#define DBG_PRINTF(ofs, ...) fprintf(ofs, __VA_ARGS__)
#define DBG_REPLACE(ofs, ...) describe(ofs, __VA_ARGS__)
#else
#define DBG_PRINTF(ofs, ...)
#define DBG_REPLACE(ofs, ...)
#endif

static int optimize_node(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags);

void
azo_optimizer_setup(AZOOptimizer *opt, AZOCompiler *comp)
{
	opt->comp = comp;
}

void
azo_optimizer_release(AZOOptimizer *opt)
{
	opt->comp = NULL;
}

/**
 * @brief Collect all variable references that change value in given node
 * 
 * We mark all assigns, ++ and -- operations.
 * Skip function bodies because these create a new frame.
 * 
 * @param opt The optimizer
 * @param node The node to analyze
 * @param vars Existing list of variables
 * @return Updated list of variables 
 */
static AZOVariableList *
tag_assigns(AZOOptimizer *opt, AZONode *node, AZOVariableList *vars)
{
	switch (node->term.type) {
		case AZO_TERM_FUNCTION: {
			/* Return type has to be already resolved to constant class */
			AZONode *ret = node->children;
			AZONode *args = ret->next;
			AZONode *body = args->next;
			/* Process args for prefix/suffix operations */
			vars = tag_assigns(opt, args, vars);
			/* Function body is a separate frame and does not affect locals */
			break;
		}
		case AZO_TERM_PREFIX:
			if ((node->term.subtype != AZO_TERM_PREFIX_INCREMENT) && (node->term.subtype != AZO_TERM_PREFIX_DECREMENT)) {
				for (AZONode *child = node->children; child; child = child->next) {
					vars = tag_assigns(opt, child, vars);
				}
				break;
			}
			/* fall through */
		case AZO_TERM_SUFFIX: {
			AZONode *ref = node->children;
			if (AZO_NODE_IS(ref, AZO_TERM_VARIABLE, AZO_TERM_VARIABLE_LOCAL)) {
				DBG_PRINTF(stderr, "tag_assigns: %s is trashed by ++/--\n", ref->value.v.string->str);
				vars = azo_var_list_set(vars, ref->value.v.string, ref->var_idx, NULL);
			}
			break;
		}
		case AZO_TERM_ASSIGN: {
			for (AZONode *ref = node->children; ref->next; ref = ref->next) {
				if (AZO_NODE_IS(ref, AZO_TERM_VARIABLE, AZO_TERM_VARIABLE_LOCAL)) {
					DBG_PRINTF(stderr, "tag_assigns: %s is trashed by assign\n", ref->value.v.string->str);
					vars = azo_var_list_set(vars, ref->value.v.string, ref->var_idx, NULL);
				}
			}
			break;
		}
		default:
			for (AZONode *child = node->children; child; child = child->next) {
				vars = tag_assigns(opt, child, vars);
			}
			break;
	}
	return vars;
}

/* Convert a constant node's value to the target type (mode-aware) and store the
 * result in dst. The result is the value a variable would hold at runtime. */
static void
optimize_const_value (AZOOptimizerCtx *ctx, const AZONode *const_node, unsigned int to_type, AZPackedValue *dst)
{
	/* The null constant has no implementation (NONE) */
	unsigned int from_type = const_node->value.impl ? AZ_IMPL_TYPE (const_node->value.impl) : AZ_TYPE_NONE;
	dst->impl = NULL;
	if (AZ_TYPE_IS_ARITHMETIC (to_type) && AZ_TYPE_IS_ARITHMETIC (from_type) && (to_type != from_type)) {
		AZValue result;
		unsigned int flags = 0;
		unsigned int result_code = azo_calculate_convert (ctx->calc_mode, to_type, from_type, &const_node->value.v, &result, &flags);
		if (result_code == AZO_CALCULATE_OK) {
			az_packed_value_set_from_type_value (dst, to_type, &result);
			return;
		}
		return;
	}
	az_packed_value_copy (dst, const_node->value.impl, &const_node->value.v);
}

static AZOVariableList *optimize_const_assign(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, AZOVariableList *vars);

/* Process the internal defer blocks of a block in execution order: LIFO, i.e.
 * reverse order of appearance (the last declared defer runs first at scope exit) */
static AZOVariableList *
optimize_const_assign_defers (AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *child, AZOVariableList *vars)
{
	if (!child) return vars;
	/* Later siblings first */
	vars = optimize_const_assign_defers (opt, ctx, child->next, vars);
	if (AZO_NODE_IS (child, AZO_TERM_BLOCK, AZO_TERM_BLOCK_DEFER)) {
		vars = optimize_const_assign (opt, ctx, child, vars);
	}
	return vars;
}

/* Process a block's children as if its internal defer blocks were sub-blocks
 * gathered at the end in LIFO order: first everything except the defers, then
 * the defers in reverse order of appearance */
static AZOVariableList *
optimize_const_assign_block (AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, AZOVariableList *vars)
{
	/* First pass: everything except internal defer blocks */
	for (AZONode *child = node->children; child; child = child->next) {
		if (AZO_NODE_IS (child, AZO_TERM_BLOCK, AZO_TERM_BLOCK_DEFER)) continue;
		vars = optimize_const_assign (opt, ctx, child, vars);
	}
	/* Second pass: internal defers in execution order */
	return optimize_const_assign_defers (opt, ctx, node->children, vars);
}

/* Classic for has four children (init, cond, step, body), iteration for has
 * three (declaration, iterable, body) */
static int
is_iteration_for (const AZONode *node)
{
	return !node->children->next->next->next;
}

static AZOVariableList *
optimize_const_assign(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, AZOVariableList *vars)
{
	switch(node->term.type) {
		case AZO_TERM_KEYWORD:
			if (node->term.subtype == AZO_KEYWORD_FOR) {
				/* Classic for: init, cond, step, body; iteration for: declaration,
				 * iterable, body - detected by the presence of the fourth child */
				AZONode *init = node->children;
				AZONode *cond = init->next;
				AZONode *step = cond->next;
				AZONode *body = is_iteration_for(node) ? step : step->next;

				/* Process init (or the iteration declaration) with parent list */
				vars = optimize_const_assign(opt, ctx, init, vars);

				/* Changed list of cond, step and body */
				AZOVariableList *trashed = tag_assigns(opt, cond, NULL);
				if (!is_iteration_for(node)) trashed = tag_assigns(opt, step, trashed);
				trashed = tag_assigns(opt, body, trashed);

				/* Remove trashed from vars */
				vars = azo_var_list_remove_all(vars, trashed);

				/* Process body for local const-ness */
				vars = optimize_const_assign(opt, ctx, body, vars);
				/* fixme: In theory step can contain local const-ness but it is really a corner-case */

				/* Remove again in case they were added */
				vars = azo_var_list_remove_all(vars, trashed);
				azo_var_list_free(trashed);
			} else if (node->term.subtype == AZO_KEYWORD_WHILE) {
				AZONode *cond = node->children;
				AZONode *body = cond->next;

				/* Changed list of cond and body */
				AZOVariableList *trashed = tag_assigns(opt, cond, NULL);
				trashed = tag_assigns(opt, body, trashed);

				/* Remove trashed from vars */
				vars = azo_var_list_remove_all(vars, trashed);

				/* Process body for local const-ness */
				vars = optimize_const_assign(opt, ctx, body, vars);
				/* fixme: In theory step can contain local const-ness but it is really a corner-case */

				/* Remove again in case they were added */
				vars = azo_var_list_remove_all(vars, trashed);
				azo_var_list_free(trashed);
			} else if (node->term.subtype == AZO_KEYWORD_DO) {
				AZONode *block = node->children;
				AZONode *cond = block->next;
				
				AZOVariableList *trashed = tag_assigns(opt, block, NULL);
				trashed = tag_assigns(opt, cond, trashed);

				/* Remove trashed from vars */
				vars = azo_var_list_remove_all(vars, trashed);

				/* Process body for local const-ness */
				vars = optimize_const_assign(opt, ctx, block, vars);
				/* fixme: In theory step can contain local const-ness but it is really a corner-case */

				/* Remove again in case they were added */
				vars = azo_var_list_remove_all(vars, trashed);
				azo_var_list_free(trashed);
			} else if (node->term.subtype == AZO_KEYWORD_TRY) {
				AZONode *body = node->children;
				/* Variables assigned in the try body are unreliable in every catch
				 * clause (the body may be interrupted at any point) and after the
				 * whole try; variables assigned in a catch are unreliable only
				 * after the try. */
				AZOVariableList *trashed_body = tag_assigns(opt, body, NULL);
				AZOVariableList *trashed_catches = NULL;
				for (AZONode *clause = body->next; clause; clause = clause->next) {
					trashed_catches = tag_assigns(opt, clause->children->next->next, trashed_catches);
				}
				/* Process the body with a copy (sequential tracking is valid inside) */
				AZOVariableList *copy = azo_var_list_duplicate(vars);
				copy = optimize_const_assign(opt, ctx, body, copy);
				azo_var_list_free(copy);
				/* Each catch starts from the pre-try state minus body assignments;
				 * the binding shadows any outer constant of the same name */
				for (AZONode *clause = body->next; clause; clause = clause->next) {
					AZONode *binding = clause->children;
					AZONode *cbody = clause->children->next->next;
					AZOVariableList *cvars = azo_var_list_remove_all(azo_var_list_duplicate(vars), trashed_body);
					cvars = azo_var_list_remove(cvars, binding->value.v.string);
					cvars = optimize_const_assign(opt, ctx, cbody, cvars);
					azo_var_list_free(cvars);
				}
				/* Continuation: trash everything assigned in the body or any catch */
				vars = azo_var_list_remove_all(vars, trashed_body);
				vars = azo_var_list_remove_all(vars, trashed_catches);
				azo_var_list_free(trashed_body);
				azo_var_list_free(trashed_catches);
			} else if (node->term.subtype == AZO_KEYWORD_IF) {
				AZONode *cond = node->children;
				AZONode *if_true = cond->next;
				AZONode *if_false = if_true->next;
				
				/* Process init with parent list */
				vars = optimize_const_assign(opt, ctx, cond, vars);

				AZOVariableList *trashed = tag_assigns(opt, if_true, NULL);
				if (if_false) trashed = tag_assigns(opt, if_false, trashed);

				/* Process both bodies with copies of parent list */
				AZOVariableList *copy = azo_var_list_duplicate(vars);
				copy = optimize_const_assign(opt, ctx, if_true, copy);
				azo_var_list_free(copy);
				if (if_false) {
					copy = azo_var_list_duplicate(vars);
					copy = optimize_const_assign(opt, ctx, if_false, copy);
					azo_var_list_free(copy);
				}

				/* Remove trashed from the original */
				vars = azo_var_list_remove_all(vars, trashed);
				azo_var_list_free(trashed);
			} else {
				for (AZONode *child = node->children; child; child = child->next) {
					vars = optimize_const_assign(opt, ctx, child, vars);
				}
			}
			break;
		case AZO_TERM_DECLARATION: {
			/* If const add to list, if not const remove from list (overwriting can only happen in function body) */
			AZONode *name = node->children;
			/* Variable declaration is the only place where variable reference survives */
			assert(name->term.type == AZO_TERM_VARIABLE);
			AZONode *init = name->next;
			/* The initializer may have side effects (e.g. x++ in y = x++) that
			 * invalidate constants - tag_assigns finds them without substituting
			 * constants into the initializer itself */
			if (init) {
				AZOVariableList *trashed = tag_assigns(opt, init, NULL);
				vars = azo_var_list_remove_all(vars, trashed);
				azo_var_list_free(trashed);
			}
			/* Only stack (local) variables are const-substitutable */
			if (AZO_NODE_IS(name, AZO_TERM_VARIABLE, AZO_TERM_VARIABLE_LOCAL)) {
				if (init && init->term.type == AZO_TERM_CONSTANT) {
					AZPackedValue const_value;
					optimize_const_value(ctx, init, name->type, &const_value);
					vars = azo_var_list_set(vars, name->value.v.string, name->var_idx, &const_value);
					az_packed_value_clear(&const_value);
				} else {
					vars = azo_var_list_remove(vars, name->value.v.string);
				}
			}
			break;
		}
		case AZO_TERM_FUNCTION: {
			/* Proceed args with existing list, duplicate list and proceed body */
			/* Return type has to be already resolved to constant class */
			AZONode *ret, *args, *body;
			ret = node->children;
			args = ret->next;
			body = args->next;
			vars = optimize_const_assign(opt, ctx, args, vars);
			AZOVariableList *dupl = azo_var_list_duplicate(vars);
			dupl = optimize_const_assign(opt, ctx, body, dupl);
			azo_var_list_free(dupl);
			break;
		}
		case AZO_TERM_SUFFIX:
			/* Remove from list */
			/* fixme: Could calculate value */
			if (AZO_NODE_IS(node->children, AZO_TERM_VARIABLE, AZO_TERM_VARIABLE_LOCAL)) {
				vars = azo_var_list_remove(vars, node->children->value.v.string);
			} else {
				vars = optimize_const_assign(opt, ctx, node->children, vars);
			}
			break;
		case AZO_TERM_PREFIX:
			if ((node->term.subtype == AZO_TERM_PREFIX_INCREMENT) || (node->term.subtype == AZO_TERM_PREFIX_DECREMENT)) {
				/* Remove from list */
				/* fixme: Could calculate value */
				if (AZO_NODE_IS(node->children, AZO_TERM_VARIABLE, AZO_TERM_VARIABLE_LOCAL)) {
					vars = azo_var_list_remove(vars, node->children->value.v.string);
				} else {
					vars = optimize_const_assign(opt, ctx, node->children, vars);
				}
			}
			break;
		case AZO_TERM_ASSIGN: {
			/* Optimize variable list, except DO NOT replace LValue references */
			//azo_node_print_info(node, stderr, opt->comp->src, 0);
			AZONode *value = NULL;
			for (AZONode *child = node->children; child; child = child->next) {
				if (child->next) {
					if (AZO_NODE_IS(child, AZO_TERM_VARIABLE, AZO_TERM_VARIABLE_LOCAL)) continue;
					vars = optimize_const_assign(opt, ctx, child, vars);
				} else {
					vars = optimize_const_assign(opt, ctx, child, vars);
					value = child;
				}
			}
			//azo_node_print_info(value, stderr, opt->comp->src, 0);
			for (AZONode *child = node->children; child->next; child = child->next) {
				if (value->term.type == AZO_TERM_CONSTANT) {
					if (!AZO_NODE_IS(child, AZO_TERM_VARIABLE, AZO_TERM_VARIABLE_LOCAL)) continue;
					AZPackedValue const_value;
					optimize_const_value(ctx, value, child->type, &const_value);
					vars = azo_var_list_set(vars, child->value.v.string, child->var_idx, &const_value);
					az_packed_value_clear(&const_value);
				} else {
					if (!AZO_NODE_IS(child, AZO_TERM_VARIABLE, AZO_TERM_VARIABLE_LOCAL)) continue;
					vars = azo_var_list_remove(vars, child->value.v.string);
				}
			}
			//azo_node_print_info(node, stderr, opt->comp->src, 0);
			break;
		}
		case AZO_TERM_VARIABLE:
			/* If const, replace */
			if (AZO_NODE_IS(node, AZO_TERM_VARIABLE, AZO_TERM_VARIABLE_LOCAL)) {
				AZOVariableList *v = azo_var_list_find(vars, node->value.v.string);
				if (v && v->var.const_value.impl) {
					DBG_PRINTF(stderr, "optimize_const_assign: %s is constant\n", node->value.v.string->str);
					node->term.type = AZO_TERM_CONSTANT;
					node->type = AZ_IMPL_TYPE(v->var.const_value.impl);
					az_packed_value_copy(&node->value, v->var.const_value.impl, &v->var.const_value.v);
					opt->n_const_subst += 1;
				}
			}
			break;
		case AZO_TERM_PROGRAM:
			/* Program sentences get the same two-pass defer treatment as blocks */
			vars = optimize_const_assign_block (opt, ctx, node, vars);
			break;
		case AZO_TERM_BLOCK:
			if (node->term.subtype == AZO_TERM_BLOCK_DEFER) {
				/* Defer bodies are only reached via the enclosing block's second pass */
				for (AZONode *child = node->children; child; child = child->next) {
					vars = optimize_const_assign(opt, ctx, child, vars);
				}
			} else if (node->term.flags & AZO_TERM_FLAG_MODE_MASK) {
				/* Set context so const calculations are done properly */
				AZOOptimizerCtx lctx = *ctx;
				lctx.exception_mask = azo_compiler_mode_mask (lctx.exception_mask, node->term.flags);
				lctx.calc_mode = azo_compiler_mode_calc (node->term.flags);
				vars = optimize_const_assign_block (opt, &lctx, node, vars);
			} else {
				vars = optimize_const_assign_block (opt, ctx, node, vars);
			}
			break;
		case AZO_TERM_MODE_EXPRESSION: {
			AZOOptimizerCtx lctx = *ctx;
			lctx.exception_mask = azo_compiler_mode_mask (lctx.exception_mask, node->term.flags);
			lctx.calc_mode = azo_compiler_mode_calc (node->term.flags);
			for (AZONode *child = node->children; child; child = child->next) {
				vars = optimize_const_assign(opt, &lctx, child, vars);
			}
			break;
		}
		default:
			for (AZONode *child = node->children; child; child = child->next) {
				vars = optimize_const_assign(opt, ctx, child, vars);
			}
			break;
	}
	return vars;
}

#define noDEBUG_MEMBER_INST

/*
 * REFERENCE_PROPERTY
 *   AZO_TERM_REFERENCE_VARIABLE | AZO_TERM_REFERENCE_PROPERTY | CONSTANT
 *   AZO_TERM_REFERENCE_MEMBER
 */

static int
optimize_attribute (AZOOptimizer *opt, AZONode *expr, const AZClass *klass, const AZImplementation *impl, void *inst, AZString *str, unsigned int flags)
{
	if (inst && az_type_implements(AZ_IMPL_TYPE(impl), AZ_TYPE_ATTRIBUTE_DICT)) {
		void *attrd_inst;
		const AZAttribDictImplementation *attrd_impl = (AZAttribDictImplementation *) az_instance_get_interface (impl, inst, AZ_TYPE_ATTRIBUTE_DICT, &attrd_inst);
		AZValue64 attr_val;
		unsigned int attr_flags;
		const AZImplementation *attr_impl = az_attrib_dict_lookup (attrd_impl, attrd_inst, str, &attr_val.value, 64, &attr_flags);
		if (attr_flags & AZ_ATTRIB_ARRAY_IS_FINAL) {
			az_packed_value_set_from_impl_value (&expr->value, attr_impl, &attr_val.value);
			expr->term.type = AZO_TERM_CONSTANT;
			if (attr_impl) {
				expr->type = AZ_IMPL_TYPE(attr_impl);
				az_value_clear (attr_impl, &attr_val.value);
			} else {
				expr->type = AZ_TYPE_NONE;
			}
			azo_node_clear_children(expr);
			DBG_REPLACE("resolve_attribute: Replaced final attribute %s with '%s'\n", str, expr->value.impl, &expr->value.v);
			return 0;
		}
	}
	return 0;
}

static int
optimize_property(AZOOptimizer *opt, AZONode *expr, const AZClass *klass, const AZImplementation *impl, void *inst, AZString *str, unsigned int flags)
{
	/**
	 * @brief Try to get property from parent
	 * 
	 * REFERENCE -> CONSTANT
	 * 
	 */
	AZPropertyDef def;
	int idx = az_lookup_property (0, impl, inst, str, &def);
	if (idx >= 0) {
		AZField *field = &az_type_get_head_class (def.def_type)->props_self[idx];
		if (!inst && (AZ_FIELD_SPEC(field) == AZ_FIELD_INSTANCE)) return 0;
		if (!impl && (AZ_FIELD_SPEC(field) == AZ_FIELD_IMPLEMENTATION)) return 0;
		if (AZ_FIELD_IS_FINAL(field) && !AZ_FIELD_IS_FUNCTION(field)) {
			az_packed_value_clear(&expr->value);
			if (az_get_property_by_id (0, &def, idx, &expr->value.impl, &expr->value.v, 16)) {
				fprintf (stderr, "resolve_member: Property %s is not readable\n", str->str);
				return 1;
			}
			expr->term.type = AZO_TERM_CONSTANT;
			/* Final undefined value is not normal but we have to handle it */
			expr->type = (expr->value.impl) ? AZ_IMPL_TYPE(expr->value.impl) : AZ_TYPE_NONE;
			azo_node_clear_children(expr);
			DBG_REPLACE("resolve_member: Replaced final property %s with '%s'\n", str, expr->value.impl, &expr->value.v);
			return 0;
		}
	}
	return 0;
}

static int
optimize_chain(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	while (node) {
		int result = optimize_node(opt, ctx, node, flags);
		if (result) return result;
		node = node->next;
	}
	return 0;
}

static int
optimize_children(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	return optimize_chain(opt, ctx, node->children, flags);
}

static int
optimize_program(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	return optimize_chain(opt, ctx, node->children->next, flags);
}

static int
optimize_block(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	AZOOptimizerCtx lctx = *ctx;
	if (node->term.flags & AZO_TERM_FLAG_MODE_MASK) {
		lctx.exception_mask = azo_compiler_mode_mask (lctx.exception_mask, node->term.flags);
		lctx.calc_mode = azo_compiler_mode_calc (node->term.flags);
	}
	return optimize_children(opt, &lctx, node, flags);
}

static int
optimize_group(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	return optimize_children(opt, ctx, node, flags);
}

static int
optimize_keyword(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	if (node->term.subtype == AZO_KEYWORD_THIS) {
		/* 'this' has to be resolved */
		assert(0);
	} else if (node->term.subtype == AZO_KEYWORD_NEW) {
		/* 'new' has to be resolved to static call */
		assert(0);
	}
	/* Everything else (if/for/while/do/try/throw/...) optimizes children */
	return optimize_children(opt, ctx, node, flags);
}

static int
optimize_declaration_list(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	int result = optimize_node(opt, ctx, node->children, flags);
	if (result) return result;
	return optimize_chain(opt, ctx, node->children->next, flags);
}

static int
optimize_declaration(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	AZONode *name = node->children;
	assert(name->term.type == AZO_TERM_VARIABLE);
	if (name->next) {
		int result = optimize_node(opt, ctx, name->next, flags);
		if (result) return result;
	}
	return 0;
}

static int
optimize_argument_declaration(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	AZONode *type = node->children;
	AZONode *name = type->next;
	int result = optimize_node(opt, ctx, type, flags);
	if (result) return result;
	assert(AZO_NODE_IS(name, AZO_TERM_REFERENCE, AZO_TERM_REFERENCE_VARIABLE));
	return 0;
}

static int
optimize_function(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	AZONode *type = node->children;
	int result = optimize_node(opt, ctx, type, flags);
	if (result) return result;
	AZONode *args = type->next;
	result = optimize_node(opt, ctx, args, flags);
	if (result) return result;
	AZONode *body = args->next;
	// fixme: Think out the frame/context management
	AZOOptimizerCtx new_ctx = *ctx;
	new_ctx.frame = opt->comp->frames[node->frame_idx];
	result = optimize_node(opt, &new_ctx, body, flags);
	if (result) return result;
	return 0;
}

static int
optimize_function_call(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	if (node->term.subtype == AZO_TERM_FUNCTION_CALL_PLAIN) {
		AZONode *ref = node->children;
		assert (ref != NULL);
		AZONode *args = ref->next;
		assert(args != NULL);
		int result = optimize_node(opt, ctx, ref, flags);
		if (result) return result;
		result = optimize_node(opt, ctx, args, flags);
		if (result) return result;
	} else {
		AZONode *base = node->children;
		assert (base != NULL);
		AZONode *name = base->next;
		AZONode *args = name->next;
		assert(args != NULL);
		int result = optimize_node(opt, ctx, base, flags);
		if (result) return result;
		result = optimize_node(opt, ctx, args, flags);
		if (result) return result;
	}

#if 0
	/* If reference is already constant we have nothing to do */
	if (ref->term.type == AZO_TERM_CONSTANT) return 0;
	/* If reference is variable we cannot optimize */
	if (ref->term.type == AZO_TERM_VARIABLE) return 0;

	// fixme: This messes up this handling
	/* Test if arguments list is constant */
	unsigned int n_args = 0;
	unsigned int arg_types[32];
	for (AZONode *child = args->children; child; child = child->next) {
		if (child->term.type != AZO_TERM_CONSTANT) return 0;
		arg_types[n_args] = child->term.subtype;
		n_args += 1;
		if (n_args >= 32) return 0;
	}
	/* All arguments are constants */
	/* Find klass/impl/inst */
	const AZClass *klass;
	const AZImplementation *impl;
	void *inst;
	AZString *str;
	if (ref->term.subtype == AZO_TERM_REFERENCE_PROPERTY) {
		AZONode *parent, *member;
		parent = ref->children;
		member = parent->next;
		if (parent->term.type != AZO_TERM_CONSTANT) return 0;
		assert(AZO_NODE_IS(member, AZO_TERM_REFERENCE, AZO_TERM_REFERENCE_MEMBER));
		klass = az_type_get_class (parent->term.subtype);
		inst = az_value_get_inst(parent->value.impl, &parent->value.v, &impl);
		str = member->value.v.string;
	} else {
		fprintf (stderr, "azo_compiler_resolve_function_call: unknown reference subtype\n");
		return 1;
	}
	/* Lookup function */
	AZFunctionSignature *sig = az_function_signature_new(AZ_CLASS_TYPE(klass), AZ_TYPE_ANY, n_args, arg_types);
	AZPropertyDef def;
	int idx = az_lookup_function (0, impl, inst, str, sig->sig_type, &def);
	az_function_signature_delete (sig);
	if (idx < 0) return 0;
	AZField *field = &az_type_get_head_class (def.def_type)->props_self[idx];
	if (!AZ_FIELD_IS_FINAL(field)) return 0;
	assert(AZ_FIELD_IS_FUNCTION(field));
	/* Found a final function with proper signature */
	const AZImplementation *prop_impl;
	AZValue64 prop_val;
	if (!az_get_property_by_id (0, def_type, def_impl, def_inst, idx, &prop_impl, &prop_val.value, 64)) {
		fprintf (stderr, "azo_compiler_resolve_function_call: Property %s is not readable\n", str->str);
		return 1;
	}
	if (prop_impl == NULL) {
		fprintf(stderr, "optimize_function_call: Property %s is final but missing implementation\n", str->str);
		return 1;
	}
#if 1
	az_packed_value_set_from_impl_value (&ref->value, prop_impl, &prop_val.value);
	ref->term.type = AZO_TERM_CONSTANT;
	ref->type = AZ_IMPL_TYPE(prop_impl);
	az_value_clear (prop_impl, &prop_val.value);
#ifdef DEBUG_RESOLVE_FUNCTION_CALL
	fprintf (stderr, "azo_compiler_resolve_function_call: Replaced final function %s with constant\n", str->str);
#endif
	// fixme: This is not nice but we keep parent for now as this implementation for call

	//while (ref->children) {
	//	child = ref->children;
	//	expr->children = child->next;
	//	azo_node_free_tree (child);
	//}
#endif
#endif
	return 0;
}

static int
optimize_array_element(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	AZONode *ref = node->children;
	assert(ref != NULL);
	int result = optimize_node(opt, ctx, ref, flags);
	if (result) return result;
	AZONode *idx = ref->next;
	assert(idx != NULL);
	result = optimize_node(opt, ctx, idx, flags);
	if (result) return result;
	return 0;
}

static int
optimize_list(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	return optimize_children(opt, ctx, node, flags);
}

static int
optimize_reference(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	/* REFERENCE_VARIBLE has to be resolved to CONSTANT, VARIABLE, REFERENCE_PROPERTY, REFERENCE_ATTRIBUTE or REFERENCE_PROPERTY_OR_ATTRIBUTE*/
	/* REFERENCE_MEMBER is never seen alone */
	assert((node->term.subtype == AZO_TERM_REFERENCE_PROPERTY) || (node->term.subtype == AZO_TERM_REFERENCE_ATTRIBUTE) || (node->term.subtype == AZO_TERM_REFERENCE_PROPERTY_OR_ATTRIBUTE));
	AZONode *parent = node->children;
	AZONode *member = parent->next;
	assert(AZO_NODE_IS(member, AZO_TERM_REFERENCE, AZO_TERM_REFERENCE_MEMBER));
	int result = optimize_node(opt, ctx, parent, flags);
	if (result) return result;
	if (parent->term.type != AZO_TERM_CONSTANT) return 0;
	const AZImplementation *impl;
	void *inst = az_value_get_inst (parent->value.impl, &parent->value.v, &impl);
	if (AZO_NODE_IS(node, AZO_TERM_REFERENCE, AZO_TERM_REFERENCE_PROPERTY)) {
		return optimize_property (opt, node, AZ_CLASS_FROM_IMPL(impl), impl, inst, member->value.v.string, flags);
	} else if (AZO_NODE_IS(node, AZO_TERM_REFERENCE, AZO_TERM_REFERENCE_ATTRIBUTE)) {
		return optimize_attribute(opt, node, AZ_CLASS_FROM_IMPL(impl), impl, inst, member->value.v.string, flags);
	} else if (AZO_NODE_IS(node, AZO_TERM_REFERENCE, AZO_TERM_REFERENCE_PROPERTY_OR_ATTRIBUTE)) {
		result = optimize_property (opt, node, AZ_CLASS_FROM_IMPL(impl), impl, inst, member->value.v.string, flags);
		if (!result) return 0;
		if (node->term.type == AZO_TERM_CONSTANT) return 0;
		return optimize_attribute(opt, node, AZ_CLASS_FROM_IMPL(impl), impl, inst, member->value.v.string, flags);
	}
	return 0;
}

static int
optimize_literal_array(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	int result = optimize_children(opt, ctx, node, flags);
	if (result) return result;

	unsigned int size = 0;
	for (AZONode *child = node->children; child; child = child->next) {
		if (child->term.type != AZO_TERM_CONSTANT) return 0;
		size += 1;
	}
	AZValueArray *va = az_value_array_new(AZ_TYPE_ANY, size);
	unsigned int idx = 0;
	for (AZONode *child = node->children; child; child = child->next) {
		az_value_array_set_element_from_val (va, idx, child->value.impl, &child->value.v);
		idx += 1;
	}
	azo_node_clear_children(node);
	node->term.type = AZO_TERM_CONSTANT;
	node->type = AZ_TYPE_VALUE_ARRAY;
	az_packed_value_transfer_reference (&node->value, AZ_TYPE_VALUE_ARRAY, &va->reference);
	opt->n_const_subst += 1;
	return 0;
}

static int
optimize_cast(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	assert(node->children);
	assert(node->children->term.type == AZO_TERM_TYPE);
	AZONode *type = node->children;
	AZONode *expr = node->children->next;
	/* Fuse an array/map literal 'as' a signatured collection into a typed creation:
	 * keep the literal (marked typed) instead of folding it to an any constant, so the
	 * compiler emits a NEW_ARRAY/NEW_SET/NEW_MAP with the element/value type. Plain
	 * (non-signature) heads like 'as az.set' keep the literal the same way. */
	unsigned int head_type;
	if (AZ_TYPE_IS_SIGNATURE (type->type)) {
		const AZSignature *sig = az_signature_from_type (type->type);
		head_type = sig ? sig->head_type : 0;
	} else {
		head_type = type->type;
	}
	if ((head_type == AZ_TYPE_LIST) || (head_type == AZ_TYPE_COLLECTION) || (head_type == AZ_TYPE_SET)) {
		if (expr->term.type == AZO_TERM_LITERAL_ARRAY) {
			expr->type = type->type;
			return optimize_children (opt, ctx, expr, flags);
		}
	}
	if ((head_type == AZ_TYPE_MAP) || (head_type == AZ_TYPE_COLLECTION)) {
		if (expr->term.type == AZO_TERM_LITERAL_MAP) {
			expr->type = type->type;
			return optimize_children (opt, ctx, expr, flags);
		}
	}
	int result = optimize_node(opt, ctx, expr, flags);
	if (result) return result;
	return 0;
}

static int
optimize_suffix(AZOOptimizer *opt, AZONode *node, unsigned int flags)
{
	/* fixme: */
	return 0;
}

static int
optimize_prefix(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	if ((node->term.subtype != AZO_TERM_PREFIX_INCREMENT) && (node->term.subtype != AZO_TERM_PREFIX_DECREMENT)) {
		if ((node->term.type == AZO_TERM_CONSTANT) && (flags & AZO_OPTIMIZER_FLAG_CALC_CONST_EXPRESSIONS)) {
			return azo_compiler_calculate_rvalue_prefix(opt, ctx, node);
		}
	}
	return 0;
}

static int
optimize_binary(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	AZONode *lhs = node->children;
	assert(lhs);
	AZONode *rhs = lhs->next;
	assert(rhs);
	int result = optimize_node(opt, ctx, lhs, flags);
	if (result) return result;
	result = optimize_node(opt, ctx, rhs, flags);
	if (result) return result;
	if ((lhs->term.type == AZO_TERM_CONSTANT) && (rhs->term.type == AZO_TERM_CONSTANT) && (flags & AZO_OPTIMIZER_FLAG_CALC_CONST_EXPRESSIONS)) {
		/* Calculate result */
		return azo_compiler_calculate_constant_binary(opt, ctx, node);
	}
	return 0;
}

static int
optimize_comparison(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	AZONode *lhs = node->children;
	assert(lhs);
	AZONode *rhs = lhs->next;
	assert(rhs);
	int result = optimize_node(opt, ctx, lhs, flags);
	if (result) return result;
	result = optimize_node(opt, ctx, rhs, flags);
	if (result) return result;
	if ((lhs->term.type == AZO_TERM_CONSTANT) && (rhs->term.type == AZO_TERM_CONSTANT) && (flags & AZO_OPTIMIZER_FLAG_CALC_CONST_EXPRESSIONS)) {
		return azo_compiler_calculate_constant_comparison(opt, ctx, node);
	}
	return 0;
}

static int
optimize_assign(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	AZONode *ref = node->children;
	AZONode *val = ref->next;
	return optimize_node(opt, ctx, val, flags);
}

static int
optimize_test(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	/* fixme: */
	return 0;
}

static int
optimize_select(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	int result = optimize_children(opt, ctx, node, flags);
	if (result) return result;
	AZONode *cond = node->children;
	AZONode *if_true = cond->next;
	AZONode *if_false = if_true->next;
	assert(cond && if_true && if_false);
	assert(!if_false->next);
	if ((cond->term.type == AZO_TERM_CONSTANT) && (flags & AZO_OPTIMIZER_FLAG_CALC_CONST_EXPRESSIONS)) {
		if (cond->value.impl && (AZ_IMPL_TYPE(cond->value.impl) == AZ_TYPE_BOOLEAN)) {
			az_packed_value_clear(&node->value);
			if (cond->value.v.boolean_v) {
				*node = *if_true;
				azo_node_free(if_true);
				azo_node_free_tree(if_false);
			} else {
				*node = *if_false;
				azo_node_free(if_false);
				azo_node_free_tree(if_true);
			}
			azo_node_free_tree(cond);
			opt->n_const_subst += 1;
			return 0;
		} else {
			fprintf(stderr, "optimize_select: condition is not a constant boolean\n");
			return 1;
		}
	}
	return 0;
}

static int
optimize_constant(AZOOptimizer *opt, AZONode *node, unsigned int flags)
{
	/* fixme: */
	return 0;
}

static int
optimize_variable(AZOOptimizer *opt, AZONode *node, unsigned int flags)
{
	/* fixme: */
	return 0;
}

static int
optimize_type(AZOOptimizer *opt, AZONode *node, unsigned int flags)
{
	/* fixme: */
	return 0;
}

static int
optimize_node(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *node, unsigned int flags)
{
	int result = 0;
	switch (node->term.type) {
		case AZO_TERM_INVALID:
			fprintf(stderr, "optimize_node: type = INVALID\n");
			return 1;
		case AZO_TERM_EMPTY:
			return 0;
		case AZO_TERM_MEMBER_BLOCK: {
			AZONode *this_node = node->children;
			unsigned int lresult = optimize_node(opt, ctx, this_node, flags);
			if (lresult) result = 1;
			lresult = optimize_node(opt, ctx, this_node->next, flags);
			if (lresult) result = 1;
			return result;
		}
		case AZO_TERM_PROGRAM:
			return optimize_program(opt, ctx, node, flags);
		case AZO_TERM_BLOCK:
			return optimize_block(opt, ctx, node, flags);
		case AZO_TERM_STATEMENT_GROUP:
			return optimize_group(opt, ctx, node, flags);
		case AZO_TERM_KEYWORD:
			return optimize_keyword(opt, ctx, node, flags);
		case AZO_TERM_DECLARATION_LIST:
			return optimize_declaration_list(opt, ctx, node, flags);
		case AZO_TERM_DECLARATION:
			return optimize_declaration(opt, ctx, node, flags);
		case AZO_TERM_ARGUMENT_DECLARATION:
			return optimize_argument_declaration(opt, ctx, node, flags);
		case AZO_TERM_CATCH:
			return optimize_children(opt, ctx, node, flags);
		case AZO_TERM_FUNCTION:
			return optimize_function(opt, ctx, node, flags);
		case AZO_TERM_FUNCTION_CALL:
			return optimize_function_call(opt, ctx, node, flags);
		case AZO_TERM_ARRAY_ELEMENT:
			return optimize_array_element(opt, ctx, node, flags);
		case AZO_TERM_LIST:
			return optimize_list(opt, ctx, node, flags);
		case AZO_TERM_REFERENCE:
			return optimize_reference(opt, ctx, node, flags);
		case AZO_TERM_LITERAL_ARRAY:
			return optimize_literal_array(opt, ctx, node, flags);
		case AZO_TERM_LITERAL_MAP:
			return optimize_children(opt, ctx, node, flags);
		case AZO_TERM_CAST:
			return optimize_cast(opt, ctx, node, flags);
		case AZO_TERM_SUFFIX:
			return optimize_suffix(opt, node, flags);
		case AZO_TERM_PREFIX:
			return optimize_prefix(opt, ctx, node, flags);
		case AZO_TERM_BINARY:
			return optimize_binary(opt, ctx, node, flags);
		case AZO_TERM_COMPARISON:
			return optimize_comparison(opt, ctx, node, flags);
		case AZO_TERM_ASSIGN:
			return optimize_assign(opt, ctx, node, flags);
		case AZO_TERM_TEST:
			return optimize_test(opt, ctx, node, flags);
		case AZO_TERM_SELECT:
			return optimize_select(opt, ctx, node, flags);
		case AZO_TERM_MODE_EXPRESSION: {
			AZOOptimizerCtx lctx = *ctx;
			lctx.exception_mask = azo_compiler_mode_mask (lctx.exception_mask, node->term.flags);
			lctx.calc_mode = azo_compiler_mode_calc (node->term.flags);
			return optimize_children(opt, &lctx, node, flags);
		}
		case  AZO_TERM_CONSTANT:
			return optimize_constant(opt, node, flags);
		case AZO_TERM_VARIABLE:
			return optimize_variable(opt, node, flags);
		case AZO_TERM_TYPE:
			return optimize_type(opt, node, flags);
		default:
			return 1;
	}
	return 0;
}

int
azo_compiler_optimize_program(AZOOptimizer *opt, AZOOptimizerCtx *ctx, AZONode *root, unsigned int flags)
{
	assert(AZO_NODE_IS(root, AZO_TERM_PROGRAM, AZO_TERM_GENERIC));
	unsigned int iter = 0;
	do {
		DBG_PRINTF(stderr, "---- Optimizer iteration %d ------\n", iter++);
		opt->n_const_subst = 0;
		int result = optimize_chain(opt, ctx, root->children, flags);
		if (result) return result;
		// DBG_PRINTF(stderr, "----------before--------------\n");
		//azo_node_print_info(root, stderr, opt->comp->src, 0);
		AZOVariableList *vars = optimize_const_assign(opt, ctx, root, NULL);
		//DBG_PRINTF(stderr, "----------after---------------\n");
		//azo_node_print_info(root, stderr, opt->comp->src, 0);
		azo_var_list_free(vars);
		DBG_PRINTF(stderr, "---- Num substitutions %d ------\n", opt->n_const_subst);
	} while (opt->n_const_subst > 0);
	return 0;
}
