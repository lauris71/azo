#define __AZO_RESOLVE_REFERENCES_C__

/*
* A languge implementation based on AZ
*
* Copyright (C) Lauris Kaplinski 2021
*/

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include <az/field.h>
#include <az/function.h>
#include <az/signature.h>
#include <az/string.h>

#include <az/classes/attrib-dict.h>
#include <azo/compiler/compiler.h>
#include <azo/node.h>
#include <azo/keyword.h>
#include <azo/compiler/resolver.h>
#include <azo/namespace.h>
#include <azo/errors.h>

#define noVERBOSE

#ifdef VERBOSE
#define DBG_PRINTF(...) fprintf(stdout, __VA_ARGS__)
#define DBG_REPLACE(...) describe(stdout, __VA_ARGS__)
#else
#define DBG_PRINTF(...)
#define DBG_REPLACE(S, args...)
#endif

static void
describe(FILE *ofs, const char *text, const AZString *name, const AZImplementation *impl, AZValue *val)
{
	if (impl) {
		uint8_t buf[1024];
		const AZImplementation *content_impl;
	void *content_inst = az_value_get_inst(impl, val, &content_impl);
	az_instance_to_string(content_impl, content_inst, buf, 1024);
		fprintf(ofs, text, name->str, buf);
	} else {
		fprintf(ofs, text, name->str);
	}
}

static const AZImplementation *
resolve_type_chain(AZOCompiler *comp, AZOResolveCtx *rctx, unsigned int silent, AZONode *node, AZValue *val)
{
	if (AZO_NODE_IS(node, AZO_TERM_REFERENCE, AZO_TERM_REFERENCE_VARIABLE)) {
		const AZImplementation *impl = azo_context_lookup (comp->globals, node->value.v.string, val, AZ_VALUE_MAX_SIZE);
		if (!impl) {
			if (!silent) azo_compiler_printf_message (comp, stderr, AZO_MESSAGE_ERROR, AZO_SUBSYSTEM_RESOLVER, node->term.start, node->term.end, "Global variable %s is not defined\n", node->value.v.string->str);
		}
		return impl;
	} else if (AZO_NODE_IS(node, AZO_TERM_REFERENCE, AZO_TERM_REFERENCE_PROPERTY)) {
		AZONode *parent = node->children;
		AZONode *member = parent->next;
		AZValue parent_val;
		const AZImplementation *parent_impl = resolve_type_chain(comp, rctx, silent, parent, &parent_val);
		if (!parent_impl) return NULL;
		void *adict_inst;
		const AZImplementation *content_impl;
		void *content_inst = az_value_get_inst(parent_impl, &parent_val, &content_impl);
		const AZImplementation *adict_impl = az_instance_get_interface(content_impl, content_inst, AZ_TYPE_ATTRIBUTE_DICT, &adict_inst);
		if (!adict_impl) {
			if (!silent) azo_compiler_printf_message (comp, stderr, AZO_MESSAGE_ERROR, AZO_SUBSYSTEM_RESOLVER, parent->term.start, parent->term.end, "Parent is not an attribute dictionary\n");
			az_value_clear(parent_impl, &parent_val);
			return NULL;
		}
		unsigned int adict_flags;
		const AZImplementation *impl = az_attrib_dict_lookup((const AZAttribDictImplementation *) adict_impl, (AZAttribDict *) adict_inst, member->value.v.string, val, AZ_PACKED_VALUE_MAX_SIZE, &adict_flags);
		az_value_clear(parent_impl, &parent_val);
		if (!impl) {
			if (!silent) azo_compiler_printf_message (comp, stderr, AZO_MESSAGE_ERROR, AZO_SUBSYSTEM_RESOLVER, member->term.start, member->term.end, "Property %s is not defined\n", member->value.v.string->str);
		}
		return impl;
	}
	if (!silent) azo_compiler_printf_message (comp, stderr, AZO_MESSAGE_ERROR, AZO_SUBSYSTEM_RESOLVER, node->term.start, node->term.end, "Node type not supported\n");
	return NULL;
}

/* Resolve a generic type application (TYPE_SIGNATURE node): children[0] is the head
 * name path, children[1..] the type arguments. The head resolves to a parameterized
 * class typecode and each argument recursively to a typecode (plain or nested
 * signature); az_signature_get_type interns the composite signature typecode. */
static unsigned int
resolve_type_application (AZOCompiler *comp, AZOResolveCtx *rctx, unsigned int silent, AZONode *node)
{
	AZONode *head = node->children;
	if (!head) return 1;
	AZValue head_val;
	const AZImplementation *head_impl = resolve_type_chain (comp, rctx, silent, head, &head_val);
	if (!head_impl) return 1;
	if (AZ_IMPL_TYPE (head_impl) != AZ_TYPE_CLASS) {
		if (!silent) azo_compiler_printf_message (comp, stderr, AZO_MESSAGE_ERROR, AZO_SUBSYSTEM_RESOLVER, head->term.start, head->term.end, "Expression is not a class type\n");
		az_value_clear (head_impl, &head_val);
		return 1;
	}
	uint32_t head_type = AZ_CLASS_TYPE ((AZClass *) head_val.block);
	az_value_clear (head_impl, &head_val);

	unsigned int n_args = 0;
	for (AZONode *a = head->next; a; a = a->next) n_args += 1;
	if (n_args > 255) {
		if (!silent) azo_compiler_printf_message (comp, stderr, AZO_MESSAGE_ERROR, AZO_SUBSYSTEM_RESOLVER, node->term.start, node->term.end, "Too many type arguments\n");
		return 1;
	}
	uint32_t arg_types[256];
	unsigned int i = 0;
	for (AZONode *a = head->next; a; a = a->next) {
		if (azo_compiler_resolve_type_expression (comp, rctx, silent, a)) return 1;
		arg_types[i++] = a->type;
	}

	uint32_t sig_type = az_signature_get_type (head_type, 0, n_args, arg_types);
	if (!sig_type) {
		if (!silent) azo_compiler_printf_message (comp, stderr, AZO_MESSAGE_ERROR, AZO_SUBSYSTEM_RESOLVER, node->term.start, node->term.end, "Invalid generic type (wrong number of type arguments?)\n");
		return 1;
	}

	node->term.type = AZO_TERM_TYPE;
	node->term.subtype = AZO_TERM_GENERIC;
	node->type = sig_type;
	az_packed_value_clear (&node->value);
	azo_node_clear_children (node);
	return 0;
}

int
azo_compiler_resolve_type_expression(AZOCompiler *comp, AZOResolveCtx *rctx, unsigned int silent, AZONode *node)
{
	if (node->term.type == AZO_TERM_TYPE_SIGNATURE) return resolve_type_application (comp, rctx, silent, node);
	AZValue val;
	const AZImplementation *impl = resolve_type_chain(comp, rctx, silent, node, &val);
	if (!impl) return 1;
	if (AZ_IMPL_TYPE(impl) != AZ_TYPE_CLASS) {
		if (!silent) azo_compiler_printf_message (comp, stderr, AZO_MESSAGE_ERROR, AZO_SUBSYSTEM_RESOLVER, node->term.start, node->term.end, "Expression is not a class type\n");
		az_value_clear(impl, &val);
		return 1;
	}

	node->term.type = AZO_TERM_TYPE;
	node->term.subtype = AZO_TERM_GENERIC;
	node->type = AZ_CLASS_TYPE((AZClass *) val.block);
	az_packed_value_clear(&node->value);

	azo_node_clear_children(node);
	az_value_clear(impl, &val);

	return 0;
}

/*
 * REFERENCE_ATTRIBUTE
 *   AZO_TERM_REFERENCE_VARIABLE | AZO_TERM_REFERENCE_PROPERTY | CONSTANT
 *   AZO_TERM_REFERENCE_MEMBER
 *
 * Final attribute substitution is done by the optimizer (optimize_attribute)
 */

static unsigned int
resolve_attribute_reference (AZOCompiler *comp, AZOResolveCtx *rctx, AZONode *expr)
{
	AZONode *parent = expr->children;
	unsigned int result = azo_compiler_resolve_node (comp, rctx, parent);
	if (result) return result;
	return azo_compiler_resolve_node (comp, rctx, parent->next);
}

/*
 * REFERENCE_PROPERTY
 *   AZO_TERM_REFERENCE_VARIABLE | AZO_TERM_REFERENCE_PROPERTY | CONSTANT
 *   AZO_TERM_REFERENCE_MEMBER
 */

AZOVariable *
resolve_get_vararg (AZOResolveCtx *rctx, const AZONode *node)
{
	if (!AZO_NODE_IS(node, AZO_TERM_REFERENCE, AZO_TERM_REFERENCE_VARIABLE)) return NULL;
	AZOVariable *var = azo_frame_lookup_local_var (rctx->frame, node->value.v.string);
	if (var && (var->flags & AZO_VARIABLE_FLAG_VARARG)) return var;
	return NULL;
}

static unsigned int
resolve_property (AZOCompiler *comp, AZOResolveCtx *rctx, AZONode *node)
{
	AZONode *parent = node->children;
	/* A variadic tail may only be read via .length (vals.length yields the count) */
	AZOVariable *va = resolve_get_vararg(rctx, parent);
	if (va) {
		AZONode *member = parent->next;
		if (AZO_NODE_IS(member, AZO_TERM_REFERENCE, AZO_TERM_REFERENCE_MEMBER) && !strcmp((const char *) member->value.v.string->str, "length")) {
			node->term.type = AZO_TERM_VARIABLE;
			node->term.subtype = AZO_TERM_VARIABLE_VARARG_LEN;
			node->type = AZ_TYPE_INT32;
			node->var_idx = va->pos;
			azo_node_clear_children(node);
			return 0;
		}
		azo_compiler_printf_message (comp, stderr, AZO_MESSAGE_ERROR, AZO_SUBSYSTEM_RESOLVER, member->term.start, member->term.end, "Variadic argument may only be indexed or read via .length\n");
		return 1;
	}
	unsigned int result = azo_compiler_resolve_node (comp, rctx, parent);
	if (result) return result;
	AZONode *member = parent->next;
	assert(member->term.subtype == AZO_TERM_REFERENCE_MEMBER);
	if ((parent->term.type == AZO_TERM_CONSTANT) && (AZ_IMPL_TYPE(parent->value.impl) == AZO_TYPE_NAMESPACE)) {
		/* Although namespace is AZAttribDict we resolve it as property */
		AZValue val;
		const AZImplementation *impl = azo_namespace_lookup((AZONamespace *) parent->value.v.block, member->value.v.string, &val, AZ_VALUE_MAX_SIZE);
		if (!impl) {
			azo_compiler_printf_message (comp, stderr, AZO_MESSAGE_ERROR, AZO_SUBSYSTEM_RESOLVER, member->term.start, member->term.end, "Namespace does not have member %s\n", member->value.v.string->str);
			return 1;
		}
		node->term.type = AZO_TERM_CONSTANT;
		node->type = AZ_IMPL_TYPE(impl);
		az_packed_value_set_from_impl_value(&node->value, impl, &val);
		az_value_clear(impl, &val);
		azo_node_clear_children(node);
		return 0;
	}
	return 0;
}

#define DEBUG_RESOLVE_VARIABLE

static unsigned int
resolve_variable (AZOCompiler *comp, AZOResolveCtx *rctx, AZONode *expr)
{
	assert(AZO_NODE_IS(expr, AZO_TERM_REFERENCE, AZO_TERM_REFERENCE_VARIABLE));
	assert (!expr->children);
	/*
	 * Try global context
	 *
	 * REFERENCE -> CONSTANT
	 */
#ifdef DEBUG_RESOLVE_VARIABLE
	AZString *str = expr->value.v.string;
#endif
	AZPackedValue val = {0};
	val.impl = azo_context_lookup (comp->globals, expr->value.v.string, &val.v, AZ_PACKED_VALUE_MAX_SIZE);
	if (val.impl) {
		expr->term.type = AZO_TERM_CONSTANT;
		expr->type = AZ_IMPL_TYPE(val.impl);
		az_packed_value_transfer(&expr->value, &val);
		/* If string resolved to global variable we can be sure it has at least reference left */
		DBG_REPLACE("resolve_variable: %s replaced with global object [%s]\n", str, expr->value.impl, &expr->value.v);
		return 0;
	}
	/*
	 * Try local
	 *
	 * REFERENCE -> VARIABLE, local
	 */
	AZOVariable *var = azo_frame_lookup_local_var (rctx->frame, expr->value.v.string);
	if (var) {
		if (var->flags & AZO_VARIABLE_FLAG_VARARG) {
			/* The variadic tail is not a general value: only vals[i] and vals.length
			 * are allowed, and those are intercepted before variable resolution */
			azo_compiler_printf_message (comp, stderr, AZO_MESSAGE_ERROR, AZO_SUBSYSTEM_RESOLVER, expr->term.start, expr->term.end, "Variadic argument %s may only be indexed or read via .length\n", expr->value.v.string->str);
			return 1;
		}
		DBG_PRINTF("resolve_variable: Local %s at pos %u\n", expr->value.v.string->str, var->pos);
		expr->term.type = AZO_TERM_VARIABLE;
		expr->term.flags = var->flags;
		expr->type = var->type;
		expr->var_idx = var->pos;
		if (var->flags & AZO_VARIABLE_FLAG_STATIC) {
			expr->term.subtype = AZO_TERM_VARIABLE_STATIC;
		} else if (var->flags & AZO_VARIABLE_FLAG_SHARED) {
			expr->term.subtype = AZO_TERM_VARIABLE_SHARED;
		} else {
			expr->term.subtype = AZO_TERM_VARIABLE_LOCAL;
		}
		return 0;
	}
	/*
	 * Try already defined parent variables in current frame
	 *
	 * REFERENCE -> VARIABLE, parent
	 */
	var = azo_frame_lookup_parent_var (rctx->frame, expr->value.v.string);
	if (var) {
		if (var->flags & AZO_VARIABLE_FLAG_VARARG) {
			/* A variadic tail cannot be captured by a nested frame */
			azo_compiler_printf_message (comp, stderr, AZO_MESSAGE_ERROR, AZO_SUBSYSTEM_RESOLVER, expr->term.start, expr->term.end, "Variadic argument %s may only be indexed or read via .length\n", expr->value.v.string->str);
			return 1;
		}
		DBG_PRINTF("resolve_variable: Parent %s at pos %u\n", expr->value.v.string->str, var->pos);
		expr->term.type = AZO_TERM_VARIABLE;
		expr->term.subtype = AZO_TERM_VARIABLE_CAPTURE;
		expr->type = var->type;
		expr->var_idx = var->pos;
		return 0;
	}
	/*
	 * Look up parent frames and define if needed
	 *
	 * REFERENCE -> VARIABLE, parent
	 */
	if (rctx->frame->parent) {
		/*
		 * The variable was not found neither in local nor already known parent variables
		 * Try chained lookup through all parent frames
		 */
		AZOVariable *src_var = azo_frame_lookup_chained (rctx->frame->parent, expr->value.v.string);
		if (src_var) {
			if (src_var->flags & AZO_VARIABLE_FLAG_VARARG) {
				/* A variadic tail cannot be captured by a nested frame */
				azo_compiler_printf_message (comp, stderr, AZO_MESSAGE_ERROR, AZO_SUBSYSTEM_RESOLVER, expr->term.start, expr->term.end, "Variadic argument %s may only be indexed or read via .length\n", expr->value.v.string->str);
				return 1;
			}
			/*
			 * Ensure that variable is defined (as parent) in this and all intermediate frames
			 * so it's value is passed through function calls to current frame
			 */
			var = azo_frame_ensure_variable (rctx->frame, expr->value.v.string);
			assert(var != NULL);
			DBG_PRINTF("resolve_variable: Created parent variable %s at pos %u\n", expr->value.v.string->str, var->pos);
			expr->term.type = AZO_TERM_VARIABLE;
			expr->term.subtype = AZO_TERM_VARIABLE_CAPTURE;
			expr->type = var->type;
			expr->var_idx = var->pos;
			return 0;
		}
	}
	/* Either attribute or member of this */
	if (rctx->this_variant != AZO_COMPILER_NO_THIS) {
		// fixme: It is either property or attribute, need a special node for this
		AZONode *this_node = azo_node_new(AZO_TERM_KEYWORD, AZO_KEYWORD_THIS, expr->term.start, expr->term.end);
		unsigned int lresult = azo_compiler_resolve_node(comp, rctx, this_node);
		if (lresult) {
			azo_node_free(this_node);
			return lresult;
		}
		AZONode *prop_node = azo_node_new(AZO_TERM_REFERENCE, AZO_TERM_REFERENCE_MEMBER, expr->term.start, expr->term.end);
		az_packed_value_set_string(&prop_node->value, expr->value.v.string);
		expr->term.subtype = AZO_TERM_REFERENCE_PROPERTY_OR_ATTRIBUTE;
		expr->children = this_node;
		this_node->next = prop_node;
		return 0;
	}
	azo_compiler_printf_message (comp, stderr, AZO_MESSAGE_ERROR, AZO_SUBSYSTEM_RESOLVER, expr->term.start, expr->term.end, "Variable %s is not defined\n", expr->value.v.string->str);
	return 1;
}

int
azo_compiler_resolve_reference (AZOCompiler *comp, AZOResolveCtx *rctx, AZONode *expr)
{
	assert(expr->term.type == AZO_TERM_REFERENCE);
	//fprintf(stderr, "Resolving: ");
	//azo_source_print_token(comp->src, expr->term.start, expr->term.end, stderr);
	//fprintf(stderr, "\n");
	if (expr->term.subtype == AZO_TERM_REFERENCE_VARIABLE) {
		return resolve_variable (comp, rctx, expr);
	} else if (expr->term.subtype == AZO_TERM_REFERENCE_PROPERTY) {
		return resolve_property (comp, rctx, expr);
	} else if (expr->term.subtype == AZO_TERM_REFERENCE_ATTRIBUTE) {
		return resolve_attribute_reference (comp, rctx, expr);
	} else if (expr->term.subtype == AZO_TERM_REFERENCE_PROPERTY_OR_ATTRIBUTE) {
		return resolve_property (comp, rctx, expr);
	} else if (expr->term.subtype == AZO_TERM_REFERENCE_MEMBER) {
		/* No-op */
		return 0;
	}
	assert(0);
	return 1;
}
