#define __AZO_COMPARE_C__

/*
* A languge implementation based on AZ
*
* Copyright (C) Lauris Kaplinski 2016-2018
*/

#include <string.h>

#include <az/az.h>
#include <az/boxed-value.h>
#include <az/class.h>
#include <az/primitives.h>
#include <az/value.h>

#include <azo/bytecode.h>

#include <azo/compare.h>
#include <azo/compiler/helpers.h>

/* Value families for comparison */
enum {
	AZO_FAMILY_BOOLEAN,
	AZO_FAMILY_POINTER,
	AZO_FAMILY_ARITHMETIC,
	AZO_FAMILY_BLOCK,
	AZO_FAMILY_VALUE
};

static unsigned int
get_family (unsigned int type)
{
	if (type == AZ_TYPE_BOOLEAN) return AZO_FAMILY_BOOLEAN;
	if (type == AZ_TYPE_POINTER) return AZO_FAMILY_POINTER;
	if (AZ_TYPE_IS_ARITHMETIC (type)) return AZO_FAMILY_ARITHMETIC;
	if (AZ_TYPE_IS_BLOCK (type)) return AZO_FAMILY_BLOCK;
	return AZO_FAMILY_VALUE;
}

/* A value is null if it has no type, no value storage, or is a NULL pointer/block */
/* Interfaces are block subtypes (blocks living inside another instance) and handled here as blocks */

static unsigned int
value_is_null (const AZImplementation *impl, const AZValue *val)
{
	unsigned int type;
	/* NULL impl is the canonical NONE */
	if (!impl) return 1;
	type = AZ_IMPL_TYPE (impl);
	if (!val) return 1;
	if (type == AZ_TYPE_POINTER) return !val->pointer_v;
	if (AZ_TYPE_IS_BLOCK (type)) return !val->block;
	return 0;
}

/* Unbox boxed values and interfaces for transparent comparison
 * Boxed value: the content is (box->klass->impl, &box->val)
 * Boxed interface: the interface view (box->impl, box->inst) - the instance pointer is
 * materialized into a block value so block comparison applies uniformly
 * Returns the effective implementation, stores the effective value to effective
 * (tmp provides storage for a materialized boxed interface value)
 */

static const AZImplementation *
compare_unbox (const AZImplementation *impl, const AZValue *val, AZValue *tmp, const AZValue **effective)
{
	/* Boxes are storage containers, never typed NULL themselves */
	if (impl == AZ_BOXED_VALUE_IMPL) {
		const AZBoxedValue *box = (const AZBoxedValue *) val->block;
		*effective = &box->val;
		return &box->klass->impl;
	}
	if (impl == AZ_BOXED_INTERFACE_IMPL) {
		const AZBoxedInterface *box = (const AZBoxedInterface *) val->block;
		tmp->block = box->inst;
		*effective = tmp;
		return box->impl;
	}
	*effective = val;
	return impl;
}

/* The sizes of arithmetic types for bitwise identity comparison */

static unsigned int
arith_size (unsigned int type)
{
	switch (type) {
	case AZ_TYPE_INT8:
	case AZ_TYPE_UINT8:
		return 1;
	case AZ_TYPE_INT16:
	case AZ_TYPE_UINT16:
		return 2;
	case AZ_TYPE_INT32:
	case AZ_TYPE_UINT32:
	case AZ_TYPE_FLOAT:
		return 4;
	case AZ_TYPE_INT64:
	case AZ_TYPE_UINT64:
	case AZ_TYPE_DOUBLE:
	case AZ_TYPE_COMPLEX_FLOAT:
		return 8;
	default: /* AZ_TYPE_COMPLEX_DOUBLE */
		return 16;
	}
}

unsigned int
azo_compare_equal (const AZImplementation *lhs_impl, const AZValue *lhs, const AZImplementation *rhs_impl, const AZValue *rhs, AZValue *result)
{
	unsigned int lnull, rnull, lfamily, rfamily;
	AZValue ltmp, rtmp;
	const AZValue *lval = lhs, *rval = rhs;
	result->boolean_v = 0;
	/* Unbox storage containers (boxed value/interface) for transparent comparison */
	if (lhs_impl && lhs) lhs_impl = compare_unbox (lhs_impl, lhs, &ltmp, &lval);
	if (rhs_impl && rhs) rhs_impl = compare_unbox (rhs_impl, rhs, &rtmp, &rval);
	lnull = value_is_null (lhs_impl, lval);
	rnull = value_is_null (rhs_impl, rval);
	if (lnull || rnull) {
		/* All nulls form one equality class, null vs. non-null is a valid comparison */
		result->boolean_v = lnull && rnull;
		return AZO_COMPARE_OK;
	}
	lfamily = get_family (AZ_IMPL_TYPE (lhs_impl));
	rfamily = get_family (AZ_IMPL_TYPE (rhs_impl));
	if (lfamily != rfamily) return AZO_COMPARE_INVALID_TYPE;
	switch (lfamily) {
	case AZO_FAMILY_BOOLEAN:
		result->boolean_v = ((lval->boolean_v != 0) == (rval->boolean_v != 0));
		return AZO_COMPARE_OK;
	case AZO_FAMILY_POINTER:
		result->boolean_v = (lval->pointer_v == rval->pointer_v);
		return AZO_COMPARE_OK;
	case AZO_FAMILY_ARITHMETIC:
		/* Delegate the actual value comparison to az (exact cross-type value
		 * equality; AZ_PRIM_EQ_NAN_EQUAL keeps the azo rule that NaN == NaN) */
		result->boolean_v = az_primitive_is_equal (AZ_IMPL_TYPE (lhs_impl), lval, AZ_IMPL_TYPE (rhs_impl), rval, AZ_PRIM_EQ_NAN_EQUAL);
		return AZO_COMPARE_OK;
	case AZO_FAMILY_BLOCK:
		result->boolean_v = (lval->block == rval->block);
		return AZO_COMPARE_OK;
	case AZO_FAMILY_VALUE:
		if (lhs_impl != rhs_impl) return AZO_COMPARE_DIFFERENT_TYPE;
		result->boolean_v = !memcmp (lval, rval, AZ_CLASS_FROM_IMPL (lhs_impl)->instance_size);
		return AZO_COMPARE_OK;
	default:
		return AZO_COMPARE_INVALID_TYPE;
	}
}

unsigned int
azo_compare_identical (const AZImplementation *lhs_impl, const AZValue *lhs, const AZImplementation *rhs_impl, const AZValue *rhs, AZValue *result)
{
	unsigned int lnull, rnull, type;
	AZValue ltmp, rtmp;
	const AZValue *lval = lhs, *rval = rhs;
	result->boolean_v = 0;
	/* Unbox storage containers (boxed value/interface) for transparent comparison */
	if (lhs_impl && lhs) lhs_impl = compare_unbox (lhs_impl, lhs, &ltmp, &lval);
	if (rhs_impl && rhs) rhs_impl = compare_unbox (rhs_impl, rhs, &rtmp, &rval);
	lnull = value_is_null (lhs_impl, lval);
	rnull = value_is_null (rhs_impl, rval);
	if (lnull != rnull) {
		/* Null vs. non-null is a valid comparison */
		return AZO_COMPARE_OK;
	}
	if (lnull) {
		/* Both null: identical only with the same implementation (untyped === untyped) */
		if (lhs_impl == rhs_impl) {
			result->boolean_v = 1;
			return AZO_COMPARE_OK;
		}
		return AZO_COMPARE_DIFFERENT_TYPE;
	}
	/* Different implementations cannot be identical: for non-interfaces these are
	 * different classes, for interfaces implementations of different classes -
	 * cheap test before going to the type */
	if (lhs_impl != rhs_impl) return AZO_COMPARE_DIFFERENT_TYPE;
	/* Same implementation: same type and family */
	type = AZ_IMPL_TYPE (lhs_impl);
	switch (get_family (type)) {
	case AZO_FAMILY_BOOLEAN:
		result->boolean_v = ((lval->boolean_v != 0) == (rval->boolean_v != 0));
		return AZO_COMPARE_OK;
	case AZO_FAMILY_POINTER:
		result->boolean_v = (lval->pointer_v == rval->pointer_v);
		return AZO_COMPARE_OK;
	case AZO_FAMILY_ARITHMETIC:
		/* Bitwise: -0.0 !== +0.0, NaN === NaN (same bit pattern) */
		result->boolean_v = !memcmp (lval, rval, arith_size (type));
		return AZO_COMPARE_OK;
	case AZO_FAMILY_BLOCK:
		result->boolean_v = (lval->block == rval->block);
		return AZO_COMPARE_OK;
	case AZO_FAMILY_VALUE:
		result->boolean_v = !memcmp (lval, rval, AZ_CLASS_FROM_IMPL (lhs_impl)->instance_size);
		return AZO_COMPARE_OK;
	default:
		return AZO_COMPARE_INVALID_TYPE;
	}
}

/* Ordering result of two arithmetic values via az_instance_compare (NaN is
 * AZ_NON_COMPARABLE). The comparison itself is shared between the binary and
 * the typed frontends. */

static int
compare_order (const AZImplementation *lhs_impl, const AZValue *lhs, const AZImplementation *rhs_impl, const AZValue *rhs)
{
	/* az_instance_compare expects instance pointers: primitives live inside
	 * the AZValue, so the value itself is the instance */
	return az_instance_compare (lhs_impl, lhs, rhs_impl, rhs);
}

/* Whether an ordering operation is satisfied by an az_instance_compare result
 * (AZ_NON_COMPARABLE - NaN - is unordered: no ordering operation is satisfied) */

static unsigned int
order_satisfies (unsigned int operation, int order)
{
	if (order == AZ_NON_COMPARABLE) return 0;
	switch (operation) {
	case AZO_TERM_COMPARISON_LT:
		return order == AZ_PRIM_LESS_THAN;
	case AZO_TERM_COMPARISON_LE:
		return (order == AZ_PRIM_LESS_THAN) || (order == AZ_PRIM_EQUAL);
	case AZO_TERM_COMPARISON_GT:
		return order == AZ_PRIM_GREATER_THAN;
	case AZO_TERM_COMPARISON_GE:
		return (order == AZ_PRIM_GREATER_THAN) || (order == AZ_PRIM_EQUAL);
	default:
		return 0;
	}
}

unsigned int
azo_compare_binary (const AZImplementation *lhs_impl, const AZValue *lhs, const AZImplementation *rhs_impl, const AZValue *rhs, unsigned int operation, AZValue *result)
{
	unsigned int lnull, rnull, ltype, rtype;
	AZValue ltmp, rtmp;
	const AZValue *lval = lhs, *rval = rhs;
	result->boolean_v = 0;
	/* Unbox storage containers (boxed value/interface) for transparent comparison */
	if (lhs_impl && lhs) lhs_impl = compare_unbox (lhs_impl, lhs, &ltmp, &lval);
	if (rhs_impl && rhs) rhs_impl = compare_unbox (rhs_impl, rhs, &rtmp, &rval);
	lnull = value_is_null (lhs_impl, lval);
	rnull = value_is_null (rhs_impl, rval);
	if (lnull || rnull) return AZO_COMPARE_INVALID_TYPE;
	/* Only the real-valued arithmetic types (int8 through double) are orderable */
	ltype = AZ_IMPL_TYPE (lhs_impl);
	rtype = AZ_IMPL_TYPE (rhs_impl);
	if ((AZ_TYPE_INDEX (ltype) < AZ_TYPE_IDX_INT8) || (AZ_TYPE_INDEX (ltype) > AZ_TYPE_IDX_DOUBLE)) return AZO_COMPARE_INVALID_TYPE;
	if ((AZ_TYPE_INDEX (rtype) < AZ_TYPE_IDX_INT8) || (AZ_TYPE_INDEX (rtype) > AZ_TYPE_IDX_DOUBLE)) return AZO_COMPARE_INVALID_TYPE;
	result->boolean_v = order_satisfies (operation, compare_order (lhs_impl, lval, rhs_impl, rval));
	return AZO_COMPARE_OK;
}

unsigned int
azo_compare_typed (unsigned int type, const AZValue *lhs, const AZValue *rhs, unsigned int operation, AZValue *result)
{
	result->boolean_v = 0;
	if ((AZ_TYPE_INDEX (type) < AZ_TYPE_IDX_INT8) || (AZ_TYPE_INDEX (type) > AZ_TYPE_IDX_DOUBLE)) return AZO_COMPARE_INVALID_TYPE;
	/* Direct primitive comparison - NaN is unordered (AZ_NON_COMPARABLE) and
	 * satisfies no ordering operation */
	result->boolean_v = order_satisfies (operation, az_primitive_compare (type, lhs, type, rhs));
	return AZO_COMPARE_OK;
}


/* Equality comparison (== and !=)
 * Statically known same primitive type: typed fast path (EQUAL_TYPED)
 * Everything else: the full azo_compare_equal semantics (EQUAL) - null equality
 * class, exact cross-type arithmetic value equality, blocks by pointer, value
 * types by content, INVALID_TYPE on incomparable types */

static unsigned int
azo_compiler_compile_comparison_eq (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *lhs, const AZONode *rhs, const AZONode *expr, unsigned int comp_type, AZOSource *src, unsigned int reg)
{
	AZOCode *code = &ctx->frame->code;
	if (!azo_compiler_compile_expression (comp, ctx, lhs, src)) return 0;
	if (!azo_compiler_compile_expression (comp, ctx, rhs, src)) return 0;
	if ((lhs->type == rhs->type) && AZ_TYPE_IS_PRIMITIVE (lhs->type)) {
		azo_code_write_EQUAL_TYPED (code, lhs->type, expr);
		ctx->n_stack -= 1;
	} else {
		azo_code_write_ic (code, AZO_TC_EQUAL, expr);
		ctx->n_stack -= 1;
	}
	if (comp_type == AZO_TERM_COMPARISON_NE) {
		azo_code_write_ic (code, AZO_TC_LOGICAL_NOT, expr);
	}
	return 1;
}

/* Identity comparison (=== and !==): always the full azo_compare_identical
 * semantics (implementation + value identity) - no typed variant needed because
 * there are no costly non-matching type arithmetic comparisons */

static unsigned int
azo_compiler_compile_comparison_identical (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *lhs, const AZONode *rhs, const AZONode *expr, unsigned int comp_type, AZOSource *src, unsigned int reg)
{
	AZOCode *code = &ctx->frame->code;
	if (!azo_compiler_compile_expression (comp, ctx, lhs, src)) return 0;
	if (!azo_compiler_compile_expression (comp, ctx, rhs, src)) return 0;
	azo_code_write_ic (code, AZO_TC_IDENTICAL, expr);
	ctx->n_stack -= 1;
	if (comp_type == AZO_TERM_COMPARISON_NOT_IDENTICAL) {
		azo_code_write_ic (code, AZO_TC_LOGICAL_NOT, expr);
	}
	return 1;
}

/* Ordering comparison (< <= > >=)
 * Statically known same arithmetic primitive type: typed fast path
 * (COMPARE_*_TYPED - direct primitive comparison)
 * Everything else: the universal azo_compare_binary frontend (COMPARE_*)
 * which compares across types exactly and throws INVALID_TYPE on
 * non-orderable operands */

static unsigned int
azo_compiler_compile_comparison_lg (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *lhs, const AZONode *rhs, const AZONode *expr, AZOSource *src, unsigned int reg)
{
	AZOCode *code = &ctx->frame->code;
	if (!azo_compiler_compile_expression (comp, ctx, lhs, src)) return 0;
	if (!azo_compiler_compile_expression (comp, ctx, rhs, src)) return 0;
	/* Use the TYPED opcode when both operands are already the same orderable
	 * primitive type (int8..double) */
	unsigned int typed = 0;
	if ((lhs->type == rhs->type) && (AZ_TYPE_INDEX (lhs->type) >= AZ_TYPE_IDX_INT8) && (AZ_TYPE_INDEX (lhs->type) <= AZ_TYPE_IDX_DOUBLE)) {
		typed = 1;
	}
	switch (expr->term.subtype) {
	case AZO_TERM_COMPARISON_LT:
		if (typed) azo_code_write_COMPARE_TYPED (code, AZO_TC_COMPARE_LT_TYPED, lhs->type, expr);
		else azo_code_write_ic (code, AZO_TC_COMPARE_LT, expr);
		break;
	case AZO_TERM_COMPARISON_LE:
		if (typed) azo_code_write_COMPARE_TYPED (code, AZO_TC_COMPARE_LE_TYPED, lhs->type, expr);
		else azo_code_write_ic (code, AZO_TC_COMPARE_LE, expr);
		break;
	case AZO_TERM_COMPARISON_GT:
		if (typed) azo_code_write_COMPARE_TYPED (code, AZO_TC_COMPARE_GT_TYPED, lhs->type, expr);
		else azo_code_write_ic (code, AZO_TC_COMPARE_GT, expr);
		break;
	case AZO_TERM_COMPARISON_GE:
		if (typed) azo_code_write_COMPARE_TYPED (code, AZO_TC_COMPARE_GE_TYPED, lhs->type, expr);
		else azo_code_write_ic (code, AZO_TC_COMPARE_GE, expr);
		break;
	default:
		fprintf (stderr, "azo_compiler_compile_comparison_lg: Invalid subtype %u\n", expr->term.subtype);
		return 0;
	}
	ctx->n_stack -= 1;
	return 1;
}

unsigned int
azo_compiler_compile_comparison (AZOCompiler *comp, AZOCompilerContext *ctx, const AZONode *lhs, const AZONode *rhs, const AZONode *expr, AZOSource *src, unsigned int reg)
{
	if ((expr->term.subtype == AZO_TERM_COMPARISON_E) || (expr->term.subtype == AZO_TERM_COMPARISON_NE)) {
		return azo_compiler_compile_comparison_eq (comp, ctx, lhs, rhs, expr, expr->term.subtype, src, reg);
	} else if ((expr->term.subtype == AZO_TERM_COMPARISON_IDENTICAL) || (expr->term.subtype == AZO_TERM_COMPARISON_NOT_IDENTICAL)) {
		return azo_compiler_compile_comparison_identical (comp, ctx, lhs, rhs, expr, expr->term.subtype, src, reg);
	} else {
		return azo_compiler_compile_comparison_lg (comp, ctx, lhs, rhs, expr, src, reg);
	}
}

