#define __AZO_INTERPRETER_C__

/*
* A languge implementation based on AZ
*
* Copyright (C) Lauris Kaplinski 2016
*/

#define DEBUG_COMP 1

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include <arikkei/arikkei-iolib.h>
#include <arikkei/arikkei-strlib.h>

#include <az/classes/active-object.h>
#include <az/boxed-interface.h>
#include <az/boxed-value.h>
#include <az/properties.h>
#include <az/private.h>
#include <az/class.h>
#include <az/field.h>
#include <az/collections/list.h>
#include <az/collections/map.h>
#include <az/collections/hash-map.h>
#include <az/collections/hash-set.h>
#include <az/primitives.h>
#include <az/string.h>
#include <az/function.h>
#include <az/reference.h>
#include <az/value.h>
#include <az/classes/value-array.h>
#include <az/classes/active-object.h>
#include <az/object.h>

#include <azo/bytecode.h>
#include <azo/compare.h>
#include <azo/calculate.h>
#include <azo/compiled-function.h>
#include <azo/private.h>
#include <azo/defer.h>

#include <azo/interpreter.h>

AZOInterpreter *
azo_interpreter_new (AZOContext *ctx)
{
	AZOInterpreter *intr = (AZOInterpreter *) malloc (sizeof (AZOInterpreter));
	memset (intr, 0, sizeof (AZOInterpreter));

	intr->size_frames = 16;
	intr->frames = (AZOFrameBase *) malloc (intr->size_frames * sizeof (AZOFrameBase));
	intr->frames[0].elem_base = 0;
	intr->frames[0].data_base = 0;
	intr->frames[0].locals = 0;
	intr->n_frames = 1;
	intr->ctx = ctx;

	az_instance_init_by_type (&intr->stack, AZO_TYPE_STACK);

	intr->flags = AZO_INTR_FLAG_CHECK_ARGS | AZO_INTR_DEFAULT_MASK;

	return intr;
}

void
interpreter_delete (AZOInterpreter *intr)
{
	az_instance_finalize_by_type (&intr->stack, AZO_TYPE_STACK);
	free (intr->frames);
	free (intr);
}

void
azo_interpreter_init(AZOInterpreter *intr)
{
	intr->flags = AZO_INTR_FLAG_CHECK_ARGS | AZO_INTR_DEFAULT_MASK;
	intr->vals[0].impl = NULL;
	intr->vals[1].impl = NULL;
}

void
azo_intepreter_push_instance (AZOInterpreter *intr, const AZImplementation *impl, void *inst)
{
	azo_stack_push_instance (&intr->stack, impl, inst);
}

void
azo_intepreter_push_value (AZOInterpreter *intr, const AZImplementation *impl, const AZValue *val)
{
	azo_stack_push_value (&intr->stack, impl, val);
}

void
azo_intepreter_push_elements (AZOInterpreter *intr, unsigned int n_elements, const AZStoreElement elements[], AZValue data[])
{
	azo_stack_push_elements (&intr->stack, n_elements, elements, data);
}

static void azo_interpreter_run_code(AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ipc, const uint8_t *end);

static void
intr_trace_push (AZOInterpreter *intr, AZOInterpreterCtx *ictx, unsigned int ip)
{
	AZOContext *ctx = intr->ctx;
	if (ctx->n_traces < 64) {
		azo_stack_trace_element_set(&ctx->traces[ctx->n_traces], ictx->prog, ip);
		ctx->n_traces += 1;
	} else {
		ctx->n_truncated += 1;
	}
}

/*
 * Unwind the current frame after an exception: pop values, run defers, scan
 * catch handle runs. On a match the run and the flags word are popped, the
 * flags restored, a fresh exception value materialized at the flags position
 * and the catch address returned; otherwise NULL (unwind continues in the
 * caller frame).
 */
static const uint8_t *
intr_unwind (AZOInterpreter *intr, AZOInterpreterCtx *ictx)
{
	assert(intr->ctx->az_ctx.exc.type);
	unsigned int frame_base = intr->frames[intr->n_frames - 1].elem_base;
	while (intr->stack.length > frame_base) {
		const AZImplementation *impl = azo_stack_impl_bw (&intr->stack, 0);
		if (impl == &azo_defer_handle_class->impl) {
			AZODeferHandle handle = *((AZODeferHandle *) azo_stack_instance_bw (&intr->stack, 0));
			azo_stack_pop (&intr->stack, 1);
			if (!handle.len) {
				/* Flags handle: restore the saved flags, keeping unwinding no-throw */
				intr->flags = handle.flags | AZO_INTR_FLAG_NO_THROW;
				continue;
			}
			uint32_t flags = intr->flags;
			intr->flags |= AZO_INTR_FLAG_NO_THROW;
			unsigned int len = intr->stack.length;
			azo_interpreter_run_code (intr, ictx, ictx->tcode + handle.ip, ictx->tcode + handle.ip + handle.len);
			intr->flags = flags;
			/* A defer body that exits on a pending exception leaves its locals behind */
			while (intr->stack.length > len) azo_stack_pop (&intr->stack, 1);
		} else if (impl == AZ_IMPL_FROM_TYPE (azo_catch_handle_get_type ())) {
			/* Scan the contiguous handle run (top-down = declaration order) */
			unsigned int n_handles = 0;
			while (((int) intr->stack.length - 1 - (int) n_handles >= (int) frame_base) &&
				(azo_stack_impl_bw (&intr->stack, n_handles) == AZ_IMPL_FROM_TYPE (azo_catch_handle_get_type ()))) {
				n_handles++;
			}
			unsigned int catch_ip = 0;
			unsigned int found = 0;
			for (unsigned int i = 0; i < n_handles; i++) {
				const AZOCatchHandle *handle = (const AZOCatchHandle *) azo_stack_instance_bw (&intr->stack, i);
				if ((intr->ctx->az_ctx.exc.type == handle->type) || (intr->ctx->az_ctx.exc.mask & handle->mask)) {
					catch_ip = handle->ip;
					found = 1;
					break;
				}
			}
			/* The sentinel sits directly below the run and carries the binding position */
			unsigned int bind_pos = *((const uint32_t *) azo_stack_value_bw (&intr->stack, n_handles));
			azo_stack_pop (&intr->stack, n_handles + 1);
			if (found) {
				AZOException *exc = azo_exception_new (intr->ctx);
				AZValue val;
				val.reference = (AZReference *) exc;
				/* The exception is stored into the reserved binding slot (locals are
				 * reserved frame slots, so it cannot be pushed at a dynamic position) */
				azo_stack_push_value_transfer (&intr->stack, AZ_IMPL_FROM_TYPE (azo_exception_get_type ()), &val);
				azo_stack_exchange (&intr->stack, frame_base + bind_pos);
				azo_stack_pop (&intr->stack, 1);
				return ictx->tcode + catch_ip;
			}
		} else {
			azo_stack_pop (&intr->stack, 1);
		}
	}
	return NULL;
}

static void
azo_interpreter_run_code(AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ipc, const uint8_t *end)
{
	while (ipc && (ipc < end)) {
		unsigned int ip = ipc - ictx->tcode;
		assert((ictx->tcode <= ipc) && (ipc < end));
		ipc = azo_interpreter_interpret_tc(intr, ictx, ipc);
		if (!ipc && intr->ctx->az_ctx.exc.type && !(intr->flags & AZO_INTR_FLAG_NO_THROW)) {
			/* The exception was raised at ip (throw or call) - record it and unwind the frame;
			 * native code may raise without setting an ip - then the call site is the best we have */
			if (!intr->ctx->exc_ip) intr->ctx->exc_ip = ictx->tcode + ip;
			intr_trace_push (intr, ictx, ip);
			ipc = intr_unwind (intr, ictx);
		}
	}
}

static void
intr_rewind(AZOInterpreter *intr, AZOInterpreterCtx *ictx, unsigned int n_values)
{
	uint32_t flags = intr->flags;
	intr->flags |= AZO_INTR_FLAG_NO_THROW;
	for (unsigned int i = 0; i < n_values; i++) {
		if (azo_stack_impl_bw(&intr->stack, 0) == &azo_defer_handle_class->impl) {
			AZODeferHandle handle = *((AZODeferHandle *) azo_stack_instance_bw(&intr->stack, 0));
			azo_stack_pop(&intr->stack, 1);
			if (!handle.len) {
				/* Flags handle: restore the saved flags, keeping unwinding no-throw */
				flags = handle.flags;
				intr->flags = handle.flags | AZO_INTR_FLAG_NO_THROW;
				continue;
			}
			unsigned int len = intr->stack.length;
			azo_interpreter_run_code(intr, ictx, ictx->tcode + handle.ip, ictx->tcode + handle.ip + handle.len);
			/* A defer body that exits on a pending exception leaves its locals behind */
			while (intr->stack.length > len) azo_stack_pop (&intr->stack, 1);
		} else {
			azo_stack_pop(&intr->stack, 1);
		}
	}
	intr->flags = flags;
}

unsigned int
azo_interpreter_push_frame (AZOInterpreter *intr, unsigned int n_elements)
{
	if (intr->n_frames >= intr->size_frames) {
		intr->size_frames = intr->size_frames << 1;
		intr->frames = (AZOFrameBase *) realloc (intr->frames, intr->size_frames * sizeof (AZOFrameBase));
	}
	intr->frames[intr->n_frames].elem_base = intr->stack.length - n_elements;
	intr->frames[intr->n_frames].data_base = intr->stack.data_pos;
	/* The locals base is adjusted for variadic frames once the extra argument
	 * count is known (azo_program_interpret); by default there are no extras */
	intr->frames[intr->n_frames].locals = intr->frames[intr->n_frames].elem_base;
	return intr->n_frames++;
}

unsigned int
azo_interpreter_pop_frame (AZOInterpreter *intr, AZOInterpreterCtx *ictx)
{
	intr_rewind(intr, ictx, intr->stack.length - intr->frames[intr->n_frames - 1].elem_base);
	/* Rewind the data area, reclaiming all temporaries and transient holes */
	intr->stack.data_pos = intr->frames[intr->n_frames - 1].data_base;
	intr->n_frames -= 1;
	return intr->n_frames;
}

static inline void
set_exception_if_clear(AZOInterpreter *intr, AZOInterpreterCtx *ictx, unsigned int type, const uint8_t *ip) {
	if (!intr->ctx->az_ctx.exc.type) {
		/* The category mask is looked up from the context exception registry */
		azo_context_set_exception(intr->ctx, type, NULL, ip);
	}
	/* fixme: Think how to make it configurable, but we want to see stack contents at moment */
	azo_interpreter_print_exception(intr, ictx, stderr);
}

#define EXCEPTION(type) set_exception_if_clear(intr, ictx, type, ip);
#define EXCEPTION_THROW(type) { set_exception_if_clear(intr, ictx, type, ip); if (!(intr->flags & AZO_INTR_FLAG_NO_THROW)) return NULL; }

/* Convert value to u32, return 1 on success, fill exception data and return 0 on failure */

static unsigned int
convert_to_u32 (AZOInterpreter *intr, AZOInterpreterCtx *ictx, unsigned int *dst, const AZImplementation *impl, void *val, const uint8_t *ip)
{
	unsigned int overflow = 0;
	unsigned int negative = 0;
	unsigned int fractional = 0;
	switch (AZ_IMPL_TYPE(impl)) {
	case AZ_TYPE_UINT8:
		*dst = (unsigned int) *((unsigned char *) val);
		return 1;
	case AZ_TYPE_UINT16:
		*dst = (unsigned int) *((unsigned short *) val);
		return 1;
	case AZ_TYPE_UINT32:
		*dst = (unsigned int) *((unsigned int *) val);
		return 1;
	case AZ_TYPE_UINT64:
		if (*((unsigned long long *) val) >= 0x100000000ULL) {
			overflow = 1;
			break;
		}
		*dst = (unsigned int) *((unsigned long long *) val);
		return 1;
	case AZ_TYPE_INT8:
		if (*((char *) val) < 0) {
			negative = 1;
			break;
		}
		*dst = (unsigned int) *((char *) val);
		return 1;
	case AZ_TYPE_INT16:
		if (*((short *) val) < 0) {
			negative = 1;
			break;
		}
		*dst = (unsigned int) *((short *) val);
		return 1;
	case AZ_TYPE_INT32:
		if (*((int *) val) < 0) {
			negative = 1;
			break;
		}
		*dst = (unsigned int) *((int *) val);
		return 1;
	case AZ_TYPE_INT64:
		if (*((long long *) val) < 0) {
			negative = 1;
			break;
		}
		if (*((long long *) val) >= 0x100000000LL) {
			overflow = 1;
			break;
		}
		*dst = (unsigned int) *((long long *) val);
		return 1;
	case AZ_TYPE_FLOAT:
		if (*((float *) val) < 0) {
			negative = 1;
			break;
		}
		if (*((float *) val) >= 0x100000000LL) {
			overflow = 1;
			break;
		}
		if (fmod (*((float *) val), 1) != 0) {
			fractional = 1;
			break;
		}
		*dst = (unsigned int) *((long long *) val);
		return 1;
	case AZ_TYPE_DOUBLE:
		if (*((double *) val) < 0) {
			negative = 1;
			break;
		}
		if (*((double *) val) >= 0x100000000LL) {
			overflow = 1;
			break;
		}
		if (fmod (*((double *) val), 1) != 0) {
			fractional = 1;
			break;
		}
		*dst = (unsigned int) *((long long *) val);
		return 1;
	default:
		EXCEPTION(AZ_EXCEPTION_INVALID_VALUE);
		return 0;
	}
	if (negative || overflow) {
		EXCEPTION(AZO_EXCEPTION_CHANGE_OF_MAGNITUDE);
	} else {
		EXCEPTION(AZO_EXCEPTION_CHANGE_OF_PRECISION);
	}
	return 0;
}

/* New stack methods */

static unsigned int
test_stack_type_exact(AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip, unsigned int pos, unsigned int type)
{
	if (azo_stack_type_bw (&intr->stack, pos) != type) {
		EXCEPTION(AZ_EXCEPTION_INVALID_TYPE);
		return 0;
	}
	return 1;
}

static unsigned int
test_stack_type_is(AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip, unsigned int pos, unsigned int type)
{
	if (!az_type_is_a(azo_stack_type_bw(&intr->stack, pos), type)) {
		EXCEPTION(AZ_EXCEPTION_INVALID_TYPE);
		return 0;
	}
	return 1;
}

static unsigned int
test_stack_overflow (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip, unsigned int n_values)
{
	if ((intr->stack.length + n_values) > 65536) {
		azo_context_set_exception(intr->ctx, AZO_EXCEPTION_STACK_OVERFLOW, NULL, ip);
		return 0;
	}
	return 1;
}

#define TEST(cond, type) if (!(cond)) EXCEPTION_THROW(type);
#define CHECK(cond, type) if ((intr->flags & AZO_INTR_FLAG_CHECK_ARGS) && !(cond)) EXCEPTION_THROW(type);
#define CHECK_UNDERFLOW(n_values) CHECK(n_values <= intr->stack.length, AZO_EXCEPTION_STACK_UNDERFLOW);
#define TEST_OVERFLOW(n_values) TEST((intr->stack.length + n_values) <= 65536, AZO_EXCEPTION_STACK_OVERFLOW);

#define CHECK_TYPE_EXACT(pos,type) if ((intr->flags & AZO_INTR_FLAG_CHECK_ARGS) && !test_stack_type_exact(intr, ictx, ip, pos, type)) return NULL;
#define TEST_TYPE_EXACT(pos,type) if (!test_stack_type_exact(intr, ictx, ip, pos, type)) return NULL;
#define TEST_TYPE_IS(pos,type) if (!test_stack_type_is(intr, ictx, ip, pos, type)) return NULL;

static const unsigned char *
interpret_EXCEPTION (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	uint32_t type;
	memcpy (&type, ip + 1, 4);
	EXCEPTION_THROW(type);
	return NULL;
}

/*
 * AZO_TC_THROW U32:TYPE
 * Pop payload and message (string or none), set the context exception
 * state from the exception registry and unwind
 */
static const unsigned char *
interpret_THROW (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	uint32_t type;
	memcpy (&type, ip + 1, 4);
	CHECK_UNDERFLOW (2);
	unsigned int msg_type = azo_stack_type_bw (&intr->stack, 1);
	if ((msg_type != AZ_TYPE_NONE) && (msg_type != AZ_TYPE_STRING)) {
		/* Bad message value: throw InvalidType instead */
		azo_stack_pop (&intr->stack, 2);
		EXCEPTION_THROW (AZ_EXCEPTION_INVALID_TYPE);
		return ip + 5;
	}
	if (!intr->ctx->az_ctx.exc.type) {
		AZString *msg = NULL;
		if (msg_type == AZ_TYPE_STRING) msg = (AZString *) azo_stack_instance_bw (&intr->stack, 1);
		AZPackedValue payload = {0};
		az_packed_value_set(&payload, azo_stack_impl_bw(&intr->stack, 0), azo_stack_instance_bw(&intr->stack, 0));
		azo_context_set_exception_value (intr->ctx, type, msg, &payload, ip);
		az_packed_value_clear(&payload);
	}
	azo_stack_pop (&intr->stack, 2);
	if (!(intr->flags & AZO_INTR_FLAG_NO_THROW)) return NULL;
	return ip + 5;
}

/*
* AZO_TC_EXCEPTION_IF_TYPE_IS_NOT pos type
* Throw INVALID_TYPE if element at pos is not type
*/
static const unsigned char *
interpret_type_EXCEPTION (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	uint32_t pos, type;
	memcpy (&pos, ip + 1, 4);
	memcpy (&type, ip + 5, 4);
	CHECK_UNDERFLOW(pos + 1);
	if (az_type_is_a(azo_stack_type_bw(&intr->stack, pos), type)) {
		return ip + 9;
	}
	EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	return NULL;
}

/*
 * AZO_TC_EXCEPTION_IF_NOT_ASSIGNABLE_IMMEDIATE pos type
 * Throw INVALID_TYPE if element at pos is not assignable to type
 */
static const unsigned char *
interpret_exception_if_not_assignable (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	uint32_t pos, type;
	memcpy (&pos, ip + 1, 4);
	memcpy (&type, ip + 5, 4);
	CHECK_UNDERFLOW(pos + 1);
	if (az_type_is_assignable_to (azo_stack_type_bw (&intr->stack, pos), type)) {
		return ip + 9;
	}
	EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	return NULL;
}

#ifdef AZO_TC_HAS_DEBUG
static const unsigned char *
interpret_DEBUG (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	uint32_t op;
	memcpy (&op, ip + 1, 4);
	if (*ip == AZO_TC_DEBUG_STACK) {
		fprintf (stderr, "Debug: IPC = %u\n", (unsigned int) (ip - ictx->tcode));
		azo_intepreter_print_stack (intr, stderr);
	} else {
		fprintf (stderr, "Debug: %s\n", ictx->shared_data->entries[op].val.string->str);
	}
	return ip + 5;
}
#endif

static const unsigned char *
interpret_POP (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	unsigned int n_values;
	memcpy (&n_values, ip + 1, 4);
	CHECK_UNDERFLOW(n_values);
	azo_stack_pop (&intr->stack, n_values);
	return ip + 5;
}

static const unsigned char *
interpret_REWIND (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	unsigned int n_values;
	memcpy (&n_values, ip + 1, 4);
	CHECK_UNDERFLOW(n_values);
	intr_rewind(intr, ictx, n_values);
	/* If exception happened during rewind, and we are NOT part of rewinf chain, throw it here */
	/* if (intr->exc.type && !(intr->flags & AZO_INTR_FLAG_NO_THROW)) return NULL; */
	return ip + 5;
}

static const unsigned char *
interpret_REMOVE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	unsigned int first, n_values;
	memcpy (&first, ip + 1, 4);
	memcpy (&n_values, ip + 5, 4);
	CHECK_UNDERFLOW(first + n_values);
	azo_stack_remove (&intr->stack, intr->stack.length - (first + n_values), n_values);
	return ip + 9;
}

static const unsigned char *
interpret_PUSH_EMPTY (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	uint32_t type;
	memcpy (&type, ip + 1, 4);
	TEST_OVERFLOW(1);
	/* any is not instantiable - an uninitialized any variable is plain NONE */
	if (type && (type != AZ_TYPE_ANY)) {
		AZClass *klass = az_type_get_class (type);
		// fixme: This is used to reserve variables
		// fixme: The proper way would be to push NULL but reserve space
		//CHECK(!AZ_CLASS_IS_ABSTRACT(klass), AZO_EXCEPTION_INVALID_TYPE);
		azo_stack_push_value_default (&intr->stack, &klass->impl);
	} else {
		azo_stack_push_value_default (&intr->stack, NULL);
	}
	return ip + 5;
}

static const unsigned char *
interpret_PUSH_IMMEDIATE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	unsigned int type;
	AZClass *klass;
	type = ip[1];
	TEST_OVERFLOW(1);
	/* Type has to be primitive or NULL */
	CHECK(!type || AZ_TYPE_IS_PRIMITIVE(type), AZ_EXCEPTION_INVALID_TYPE);
	if (type) {
		klass = az_type_get_class (type);
		azo_stack_push_value (&intr->stack, &klass->impl, ip + 2);
		return ip + 2 + az_class_value_size(klass);
	} else {
		azo_stack_push_value (&intr->stack, NULL, NULL);
		return ip + 2;
	}
}

static const unsigned char *
interpret_PUSH_VALUE(AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	uint32_t loc;
	memcpy (&loc, ip + 1, 4);
	TEST_OVERFLOW(1);
	AZODataBlockEntry *entry = &ictx->shared_data->entries[loc];
	if (entry->flags & AZO_DATABLOCK_FLAG_WEAK) {
		AZActiveObject *obj = az_weak_reference_acquire(&entry->weak_ref);
		azo_stack_push_instance(&intr->stack,  entry->impl, obj);
		if (obj) az_object_unref((AZObject *) obj);
	} else {
		azo_stack_push_value (&intr->stack, entry->impl, &entry->val);
	}
	return ip + 5;
}

static const unsigned char *
interpret_STORE_VALUE(AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	uint32_t loc;
	memcpy (&loc, ip + 1, 4);
	unsigned int flags = ip[5];
	CHECK_UNDERFLOW(1);
	if (azo_datablock_set(ictx->shared_data, loc, azo_stack_impl_bw(&intr->stack, 0), azo_stack_instance_bw(&intr->stack, 0), flags) != AZ_OK) {
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_ACCESS);
	}
	azo_stack_pop (&intr->stack, 1);
	return ip + 6;
}

static const unsigned char *
interpret_PUSH_CAPTURE(AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	uint32_t loc;
	memcpy (&loc, ip + 1, 4);
	TEST_OVERFLOW(1);
	AZODataBlockEntry *entry = &ictx->static_data->entries[loc];
	if (entry->flags & AZO_DATABLOCK_FLAG_WEAK) {
		AZActiveObject *obj = az_weak_reference_acquire(&entry->weak_ref);
		azo_stack_push_instance(&intr->stack, entry->impl, obj);
		if (obj) az_object_unref((AZObject *) obj);
	} else {
		azo_stack_push_value (&intr->stack, entry->impl, &entry->val);
	}
	return ip + 5;
}

static const unsigned char *
interpret_STORE_CAPTURE(AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	uint32_t loc;
	memcpy (&loc, ip + 1, 4);
	unsigned int flags = ip[5];
	CHECK_UNDERFLOW(1);
	if (azo_datablock_set(ictx->static_data, loc, azo_stack_impl_bw(&intr->stack, 0), azo_stack_instance_bw(&intr->stack, 0), flags) != AZ_OK) {
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_ACCESS);
	}
	azo_stack_pop (&intr->stack, 1);
	return ip + 6;
}

static const unsigned char *
interpret_JMP_IF_SHARED_SET(AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	uint32_t loc;
	int32_t raddr;
	memcpy (&raddr, ip + 1, 4);
	memcpy (&loc, ip + 5, 4);
	const unsigned char *dst = ip + 9;
	if (ictx->shared_data->entries[loc].flags & AZO_DATABLOCK_FLAG_SET) dst = ip + 5 + raddr;
	return dst;
}

static const unsigned char *
interpret_JMP_IF_CAPTURE_SET(AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	uint32_t loc;
	int32_t raddr;
	memcpy (&raddr, ip + 1, 4);
	memcpy (&loc, ip + 5, 4);
	const unsigned char *dst = ip + 9;
	if (ictx->static_data->entries[loc].flags & AZO_DATABLOCK_FLAG_SET) dst = ip + 5 + raddr;
	return dst;
}

static const unsigned char *
interpret_DUPLICATE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	uint32_t pos;
	memcpy (&pos, ip + 1, 4);
	CHECK_UNDERFLOW(pos + 1);
	TEST_OVERFLOW(1);
	azo_stack_duplicate (&intr->stack, intr->stack.length - 1 - pos);
	return ip + 5;
}

/* The absolute stack address of a frame variable slot. Fixed argument slots
 * ([0, n_fixed)) live at elem_base; the variadic extras sit between them and
 * the remaining locals, which are therefore addressed from the locals base.
 * For non-variadic frames locals == elem_base and this reduces to elem_base + pos. */
static inline unsigned int
frame_slot_addr (AZOInterpreter *intr, AZOInterpreterCtx *ictx, unsigned int pos)
{
	unsigned int elem_base = intr->frames[intr->n_frames - 1].elem_base;
	unsigned int locals = intr->frames[intr->n_frames - 1].locals;
	unsigned int n_fixed = AZ_SIGNATURE_N_FIXED_ARGS(ictx->prog->signature);
	return (pos < n_fixed) ? (elem_base + pos) : (locals + pos);
}

static const unsigned char *
interpret_DEBUG_CHECK_STACK (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	uint32_t pos;
	memcpy (&pos, ip + 1, 4);
	/* The frame's variable area plus the compiler-tracked temporaries must match exactly */
	if (intr->stack.length != intr->frames[intr->n_frames - 1].locals + ictx->prog->n_locals + pos) {
		EXCEPTION_THROW (AZO_EXCEPTION_STACK_UNDERFLOW);
	}
	return ip + 5;
}

static const unsigned char *
interpret_DUPLICATE_FRAME (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	uint32_t pos;
	memcpy (&pos, ip + 1, 4);
	CHECK(frame_slot_addr (intr, ictx, pos) < intr->stack.length, AZO_EXCEPTION_STACK_UNDERFLOW);
	TEST_OVERFLOW(1);
	azo_stack_duplicate (&intr->stack, frame_slot_addr (intr, ictx, pos));
	return ip + 5;
}

static const unsigned char *
interpret_EXCHANGE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	unsigned int pos;
	memcpy (&pos, ip + 1, 4);
	CHECK_UNDERFLOW(pos + 1);
	azo_stack_exchange(&intr->stack, intr->stack.length - 1 - pos);
	return ip + 5;
}

static const unsigned char *
interpret_ROLL (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	unsigned int pos;
	memcpy (&pos, ip + 1, 4);
	CHECK_UNDERFLOW(pos + 1);
	azo_stack_roll(&intr->stack, intr->stack.length - 1 - pos);
	return ip + 5;
}

static const unsigned char *
interpret_EXCHANGE_FRAME (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	unsigned int pos;
	memcpy (&pos, ip + 1, 4);
	CHECK(frame_slot_addr (intr, ictx, pos) < intr->stack.length, AZO_EXCEPTION_STACK_UNDERFLOW);
	azo_stack_exchange (&intr->stack, frame_slot_addr (intr, ictx, pos));
	return ip + 5;
}

static const unsigned char *
interpret_CLEAR_FRAME (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	unsigned int pos, count;
	memcpy (&pos, ip + 1, 4);
	memcpy (&count, ip + 5, 4);
	unsigned int first = frame_slot_addr (intr, ictx, pos);
	CHECK((first + count) <= intr->stack.length, AZO_EXCEPTION_STACK_UNDERFLOW);
	for (unsigned int i = first; i < first + count; i++) {
		azo_stack_clear (&intr->stack, i);
	}
	return ip + 9;
}

static const unsigned char *
interpret_VA_LEN (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	/* The extra count is the distance between the locals base and elem_base */
	unsigned int n_extra = intr->frames[intr->n_frames - 1].locals - intr->frames[intr->n_frames - 1].elem_base;
	int32_t val = (int32_t) n_extra;
	TEST_OVERFLOW(1);
	azo_stack_push_value (&intr->stack, AZ_IMPL_FROM_TYPE(AZ_TYPE_INT32), &val);
	return ip + 1;
}

static const unsigned char *
interpret_VA_ELEMENT (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	unsigned int idx;
	CHECK_UNDERFLOW(1);
	const AZImplementation *idx_impl = azo_stack_impl_bw (&intr->stack, 0);
	if (!idx_impl) EXCEPTION_THROW(AZ_EXCEPTION_NULL_DEREFERENCE);
	if (!convert_to_u32 (intr, ictx, &idx, idx_impl, azo_stack_value_bw(&intr->stack, 0), ip)) {
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_VALUE);
	}
	unsigned int elem_base = intr->frames[intr->n_frames - 1].elem_base;
	unsigned int n_extra = intr->frames[intr->n_frames - 1].locals - elem_base;
	if (idx >= n_extra) EXCEPTION_THROW(AZ_EXCEPTION_OUT_OF_BOUNDS);
	/* The extras sit between the fixed arguments and the locals: elem_base + n_fixed + idx */
	unsigned int pos = elem_base + AZ_SIGNATURE_N_FIXED_ARGS(ictx->prog->signature) + idx;
	azo_stack_duplicate (&intr->stack, pos);
	/* [idx, value] -> [value] */
	azo_stack_remove (&intr->stack, intr->stack.length - 2, 1);
	return ip + 1;
}

/* Get the effective type of a value: signature if instance has one, else plain type */
static unsigned int
value_effective_type (AZOInterpreter *intr, unsigned int pos)
{
	const AZImplementation *impl = azo_stack_impl_bw (&intr->stack, pos);
	void *inst = azo_stack_instance_bw (&intr->stack, pos);
	if (!impl) return 0;
	
	/* Check if instance has a signature (typed collections) */
	unsigned int sig_type = az_instance_get_signature (impl, inst);
	if (sig_type) {
		return sig_type;
	}
	
	/* Plain type */
	return AZ_IMPL_TYPE (impl);
}

static const unsigned char *
interpret_TYPE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	unsigned int pos, result;
	pos = ip[1];
	CHECK_UNDERFLOW(pos + 1);
	CHECK_TYPE_EXACT(0, AZ_TYPE_UINT32);
	uint32_t type = azo_stack_uint32_bw(&intr->stack, 0);
	const AZImplementation *impl = azo_stack_impl_bw (&intr->stack, pos);
	void *inst = azo_stack_instance_bw (&intr->stack, pos);
	switch (ip[0]) {
	case AZO_TC_TYPE_IS:
		result = az_instance_is_a (impl, inst, type);
		break;
	case AZO_TC_TYPE_IMPLEMENTS:
		result = az_instance_implements (impl, inst, type);
		break;
	}
	azo_stack_pop (&intr->stack, 1);
	azo_stack_push_value (&intr->stack, AZ_IMPL_FROM_TYPE(AZ_TYPE_BOOLEAN), &result);
	return ip + 2;
}

static const unsigned char *
interpret_TYPE_IMMEDIATE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	unsigned int pos, type, result;
	pos = ip[1];
	CHECK_UNDERFLOW(pos + 1);
	memcpy (&type, ip + 2, 4);
	const AZImplementation *impl = azo_stack_impl_bw (&intr->stack, pos);
	void *inst = azo_stack_instance_bw (&intr->stack, pos);
	switch (ip[0]) {
	case AZO_TC_TYPE_EQUALS_IMMEDIATE:
		result = (value_effective_type(intr, pos) == type);
		break;
	case AZO_TC_TYPE_IS_IMMEDIATE:
		result = az_instance_is_a(impl, inst, type);
		break;
	case AZO_TC_TYPE_IMPLEMENTS_IMMEDIATE:
		result = az_instance_implements (impl, inst, type);
		break;
	}
	azo_stack_push_value (&intr->stack, AZ_IMPL_FROM_TYPE(AZ_TYPE_BOOLEAN), &result);
	return ip + 6;
}

static const unsigned char *
interpret_TYPE_OF (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	unsigned int type;
	unsigned int pos;
	pos = ip[1];
	CHECK_UNDERFLOW(pos + 1);
	if (ip[0] == AZO_TC_TYPE_OF) {
		type = azo_stack_type_bw (&intr->stack, pos);
		azo_stack_push_value (&intr->stack, AZ_IMPL_FROM_TYPE(AZ_TYPE_UINT32), &type);
	} else {
		CHECK_TYPE_EXACT(pos, AZ_TYPE_CLASS);
		AZClass *klass = (AZClass *) azo_stack_instance_bw (&intr->stack, pos);
		azo_stack_push_value (&intr->stack, AZ_IMPL_FROM_TYPE(AZ_TYPE_UINT32), &AZ_CLASS_TYPE(klass));
	}
	return ip + 2;
}

static const unsigned char *
interpret_JMP_32 (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	int32_t raddr;
	memcpy (&raddr, ip + 1, 4);
	return ip + 5 + raddr;
}

static const unsigned char *
interpret_JMP_32_COND (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	int raddr;
	const unsigned char *dst;
	memcpy (&raddr, ip + 1, 4);
	dst = ip + 5;
	switch (ip[0]) {
	case JMP_32_IF:
		CHECK_TYPE_EXACT(0, AZ_TYPE_BOOLEAN);
		if (azo_stack_boolean_bw(&intr->stack, 0)) dst += raddr;
		break;
	case JMP_32_IF_NOT:
		CHECK_TYPE_EXACT(0, AZ_TYPE_BOOLEAN);
		if (!azo_stack_boolean_bw(&intr->stack, 0)) dst += raddr;
		break;
	}
	azo_stack_pop (&intr->stack, 1);
	return dst;
}

static const unsigned char *
interpret_PROMOTE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	unsigned int pos, result;
	pos = ip[1];
	CHECK_UNDERFLOW(pos + 1);
	unsigned int type = azo_stack_uint32_bw(&intr->stack, 0);
	/* fixme: Test clamped/rounded */
	if (!azo_stack_convert_bw (&intr->stack, pos, type)) {
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_VALUE);
	}
	azo_stack_pop (&intr->stack, 1);
	return ip + 2;
}

#define EXCEPTION_THROW_MASKED(type,mask) if(!(intr->flags & mask)) EXCEPTION_THROW(type);

static const unsigned char *
interpret_convert (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip, unsigned int strict, unsigned int exact)
{
	uint32_t to_type;
	memcpy(&to_type, ip + 1, 4);
	CHECK_UNDERFLOW(1);
	unsigned int from_type = azo_stack_type_bw (&intr->stack, 0);
	if (AZ_TYPE_IS_ARITHMETIC (to_type) && AZ_TYPE_IS_ARITHMETIC (from_type) && (to_type != from_type)) {
		AZValue *from_val = azo_stack_value_bw (&intr->stack, 0);
		AZValue to_val;
		unsigned int flags = 0;
		unsigned int mode = (intr->flags & AZO_INTR_FLAG_WRAP) ? AZO_CALCULATE_MODE_WRAP : AZO_CALCULATE_MODE_SATURATE;
		unsigned int result_code = azo_calculate_convert (mode, to_type, from_type, from_val, &to_val, &flags);
		if (result_code == AZO_CALCULATE_INVALID_TYPE) {
			EXCEPTION_THROW(AZ_EXCEPTION_INVALID_VALUE);
		}
		if (flags & AZO_CALCULATE_FLAG_MAGNITUDE) {
			if (strict) {
				/* Implicit assignment: magnitude change (clamping) always throws */
				EXCEPTION_THROW(AZO_EXCEPTION_CHANGE_OF_MAGNITUDE);
			} else {
				EXCEPTION_THROW_MASKED(AZO_EXCEPTION_CHANGE_OF_MAGNITUDE, AZO_INTR_CHANGE_OF_MAGNITUDE_MASK);
			}
		}
		if (flags & AZO_CALCULATE_FLAG_ROUNDED) {
			if (exact) {
				/* Exact cast qualifier: rounding always throws */
				EXCEPTION_THROW(AZO_EXCEPTION_CHANGE_OF_PRECISION);
			} else {
				EXCEPTION_THROW_MASKED(AZO_EXCEPTION_CHANGE_OF_PRECISION, AZO_INTR_CHANGE_OF_PRECISION_MASK);
			}
		}
		if (flags & AZO_CALCULATE_FLAG_NON_FINITE) {
			EXCEPTION_THROW_MASKED(AZO_EXCEPTION_NOT_FINITE, AZO_INTR_NOT_FINITE_MASK);
		}
		/* Write the converted value back and update the element type */
		azo_stack_store_transfer_bw (&intr->stack, 0, AZ_IMPL_FROM_TYPE (to_type), &to_val);
		return ip + 5;
	}
	/* Assignment conversion (strict): values already assignable to the target pass
	 * through unchanged (same type, subtypes, interfaces). Everything else is an
	 * invalid conversion - primitive types are final and not mutually assignable,
	 * so boolean to int32 & co. require an explicit cast and must not be silently
	 * converted here */
	if (strict) {
		if (az_type_is_assignable_to (azo_stack_type_bw (&intr->stack, 0), to_type)) {
			return ip + 5;
		}
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_VALUE);
	}
	if (!azo_stack_convert_bw(&intr->stack, 0, to_type)) {
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_VALUE);
	}
	return ip + 5;
}

static const unsigned char *
interpret_CONVERT_TYPE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	return interpret_convert (intr, ictx, ip, 0, 0);
}

static const unsigned char *
interpret_CONVERT_TYPE_ASSIGN (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	return interpret_convert (intr, ictx, ip, 1, 0);
}

static const unsigned char *
interpret_CONVERT_TYPE_EXACT (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	return interpret_convert (intr, ictx, ip, 0, 1);
}

static const unsigned char *
interpret_CAST (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	uint32_t to_type;
	memcpy(&to_type, ip + 1, 4);
	CHECK_UNDERFLOW(1);
	unsigned int from_type = azo_stack_type_bw(&intr->stack, 0);
	if (!from_type) {
		/* null -> typed null */
		if (!AZ_TYPE_IS_BLOCK(to_type)) {
			EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
		}
		azo_stack_pop (&intr->stack, 1);
		azo_stack_push_instance(&intr->stack, AZ_IMPL_FROM_TYPE(to_type), NULL);
		return ip + 5;
	}
	if (az_type_is_a(from_type, to_type)) {
		/* Supertype, nop */
		return ip + 5;
	}
	if (AZ_TYPE_IS_INTERFACE(to_type)) {
		const AZImplementation *impl = azo_stack_impl_bw(&intr->stack, 0);
		void *inst = azo_stack_instance_bw(&intr->stack, 0);
		AZValue if_val;
		const AZImplementation *if_impl = az_instance_get_interface_autobox(impl, inst, to_type, &if_val);
		if (!if_impl) {
			EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
		}
		azo_stack_pop (&intr->stack, 1);
		/* Transfers the owned reference if boxed */
		azo_stack_push_value_transfer (&intr->stack, if_impl, &if_val);
		return ip + 5;
	}
	EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	return ip + 5;
}

static const unsigned char *
interpret_EQUAL_TYPED (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	AZValue result;
	unsigned int code, type;
	type = AZ_TYPE_FROM_INDEX(ip[1]);
	CHECK_TYPE_EXACT(0, type);
	CHECK_TYPE_EXACT(1, type);
	code = azo_compare_equal (azo_stack_impl_bw (&intr->stack, 1), (const AZValue *) azo_stack_value_bw (&intr->stack, 1),
		azo_stack_impl_bw (&intr->stack, 0), (const AZValue *) azo_stack_value_bw (&intr->stack, 0),
		&result);
	if (code != AZO_COMPARE_OK) EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	azo_stack_pop (&intr->stack, 2);
	azo_stack_push_value (&intr->stack, (AZImplementation *) az_type_get_class (AZ_TYPE_BOOLEAN), &result);
	return ip + 2;
}

static const unsigned char *
interpret_EQUAL (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	AZValue result;
	unsigned int code;
	CHECK_UNDERFLOW(2);
	code = azo_compare_equal (azo_stack_impl_bw (&intr->stack, 1), (const AZValue *) azo_stack_value_bw (&intr->stack, 1),
		azo_stack_impl_bw (&intr->stack, 0), (const AZValue *) azo_stack_value_bw (&intr->stack, 0),
		&result);
	if (code != AZO_COMPARE_OK) EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	azo_stack_pop (&intr->stack, 2);
	azo_stack_push_value (&intr->stack, (AZImplementation *) az_type_get_class (AZ_TYPE_BOOLEAN), &result);
	return ip + 1;
}

static const unsigned char *
interpret_IDENTICAL (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	AZValue result;
	unsigned int code;
	CHECK_UNDERFLOW(2);
	/* Identity is defined for all operand combinations: different implementations
	 * (AZO_COMPARE_DIFFERENT_TYPE) evaluate to false, only an internal family
	 * error (unreachable) throws */
	code = azo_compare_identical (azo_stack_impl_bw (&intr->stack, 1), (const AZValue *) azo_stack_value_bw (&intr->stack, 1),
		azo_stack_impl_bw (&intr->stack, 0), (const AZValue *) azo_stack_value_bw (&intr->stack, 0),
		&result);
	if (code == AZO_COMPARE_INVALID_TYPE) EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	azo_stack_pop (&intr->stack, 2);
	azo_stack_push_value (&intr->stack, (AZImplementation *) az_type_get_class (AZ_TYPE_BOOLEAN), &result);
	return ip + 1;
}

static const unsigned char *
interpret_COMPARE_LT_TYPED (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	unsigned int type, code;
	AZValue result;
	type = AZ_TYPE_FROM_INDEX(ip[1]);
	CHECK_TYPE_EXACT(0, type);
	CHECK_TYPE_EXACT(1, type);
	code = azo_compare_typed (type, azo_stack_value_bw (&intr->stack, 1), azo_stack_value_bw (&intr->stack, 0), AZO_TERM_COMPARISON_LT, &result);
	if (code != AZO_COMPARE_OK) EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	azo_stack_pop (&intr->stack, 2);
	azo_stack_push_value (&intr->stack, (AZImplementation *) az_type_get_class (AZ_TYPE_BOOLEAN), &result);
	return ip + 2;
}

static const unsigned char *
interpret_COMPARE_LE_TYPED (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	unsigned int type, code;
	AZValue result;
	type = AZ_TYPE_FROM_INDEX(ip[1]);
	CHECK_TYPE_EXACT(0, type);
	CHECK_TYPE_EXACT(1, type);
	code = azo_compare_typed (type, azo_stack_value_bw (&intr->stack, 1), azo_stack_value_bw (&intr->stack, 0), AZO_TERM_COMPARISON_LE, &result);
	if (code != AZO_COMPARE_OK) EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	azo_stack_pop (&intr->stack, 2);
	azo_stack_push_value (&intr->stack, (AZImplementation *) az_type_get_class (AZ_TYPE_BOOLEAN), &result);
	return ip + 2;
}

static const unsigned char *
interpret_COMPARE_GT_TYPED (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	unsigned int type, code;
	AZValue result;
	type = AZ_TYPE_FROM_INDEX(ip[1]);
	CHECK_TYPE_EXACT(0, type);
	CHECK_TYPE_EXACT(1, type);
	code = azo_compare_typed (type, azo_stack_value_bw (&intr->stack, 1), azo_stack_value_bw (&intr->stack, 0), AZO_TERM_COMPARISON_GT, &result);
	if (code != AZO_COMPARE_OK) EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	azo_stack_pop (&intr->stack, 2);
	azo_stack_push_value (&intr->stack, (AZImplementation *) az_type_get_class (AZ_TYPE_BOOLEAN), &result);
	return ip + 2;
}

static const unsigned char *
interpret_COMPARE_GE_TYPED (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	unsigned int type, code;
	AZValue result;
	type = AZ_TYPE_FROM_INDEX(ip[1]);
	CHECK_TYPE_EXACT(0, type);
	CHECK_TYPE_EXACT(1, type);
	code = azo_compare_typed (type, azo_stack_value_bw (&intr->stack, 1), azo_stack_value_bw (&intr->stack, 0), AZO_TERM_COMPARISON_GE, &result);
	if (code != AZO_COMPARE_OK) EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	azo_stack_pop (&intr->stack, 2);
	azo_stack_push_value (&intr->stack, (AZImplementation *) az_type_get_class (AZ_TYPE_BOOLEAN), &result);
	return ip + 2;
}

static const unsigned char *
interpret_COMPARE_LT (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	AZValue result;
	unsigned int code;
	CHECK_UNDERFLOW(2);
	code = azo_compare_binary (azo_stack_impl_bw (&intr->stack, 1), (const AZValue *) azo_stack_value_bw (&intr->stack, 1),
		azo_stack_impl_bw (&intr->stack, 0), (const AZValue *) azo_stack_value_bw (&intr->stack, 0),
		AZO_TERM_COMPARISON_LT, &result);
	if (code != AZO_COMPARE_OK) EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	azo_stack_pop (&intr->stack, 2);
	azo_stack_push_value (&intr->stack, (AZImplementation *) az_type_get_class (AZ_TYPE_BOOLEAN), &result);
	return ip + 1;
}

static const unsigned char *
interpret_COMPARE_LE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	AZValue result;
	unsigned int code;
	CHECK_UNDERFLOW(2);
	code = azo_compare_binary (azo_stack_impl_bw (&intr->stack, 1), (const AZValue *) azo_stack_value_bw (&intr->stack, 1),
		azo_stack_impl_bw (&intr->stack, 0), (const AZValue *) azo_stack_value_bw (&intr->stack, 0),
		AZO_TERM_COMPARISON_LE, &result);
	if (code != AZO_COMPARE_OK) EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	azo_stack_pop (&intr->stack, 2);
	azo_stack_push_value (&intr->stack, (AZImplementation *) az_type_get_class (AZ_TYPE_BOOLEAN), &result);
	return ip + 1;
}

static const unsigned char *
interpret_COMPARE_GT (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	AZValue result;
	unsigned int code;
	CHECK_UNDERFLOW(2);
	code = azo_compare_binary (azo_stack_impl_bw (&intr->stack, 1), (const AZValue *) azo_stack_value_bw (&intr->stack, 1),
		azo_stack_impl_bw (&intr->stack, 0), (const AZValue *) azo_stack_value_bw (&intr->stack, 0),
		AZO_TERM_COMPARISON_GT, &result);
	if (code != AZO_COMPARE_OK) EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	azo_stack_pop (&intr->stack, 2);
	azo_stack_push_value (&intr->stack, (AZImplementation *) az_type_get_class (AZ_TYPE_BOOLEAN), &result);
	return ip + 1;
}

static const unsigned char *
interpret_COMPARE_GE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	AZValue result;
	unsigned int code;
	CHECK_UNDERFLOW(2);
	code = azo_compare_binary (azo_stack_impl_bw (&intr->stack, 1), (const AZValue *) azo_stack_value_bw (&intr->stack, 1),
		azo_stack_impl_bw (&intr->stack, 0), (const AZValue *) azo_stack_value_bw (&intr->stack, 0),
		AZO_TERM_COMPARISON_GE, &result);
	if (code != AZO_COMPARE_OK) EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	azo_stack_pop (&intr->stack, 2);
	azo_stack_push_value (&intr->stack, (AZImplementation *) az_type_get_class (AZ_TYPE_BOOLEAN), &result);
	return ip + 1;
}

static const unsigned char *
interpret_LOGICAL_NOT (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	AZValue *val;
	CHECK_TYPE_EXACT(0, AZ_TYPE_BOOLEAN);
	val = azo_stack_value_bw (&intr->stack, 0);
	val->boolean_v = !val->boolean_v;
	return ip + 1;
}

static const unsigned char *
interpret_NEGATE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	CHECK_UNDERFLOW(1);
	unsigned int type = azo_stack_type_bw(&intr->stack, 0);
	AZValue *val = azo_stack_value_bw(&intr->stack, 0);
	unsigned int flags = 0;
	unsigned int mode = (intr->flags & AZO_INTR_FLAG_WRAP) ? AZO_CALCULATE_MODE_WRAP : AZO_CALCULATE_MODE_SATURATE;
	unsigned int result_code = azo_calculate_negate (mode, type, val, val, &flags);
	if (result_code == AZO_CALCULATE_INVALID_TYPE) EXCEPTION_THROW (AZ_EXCEPTION_INVALID_TYPE);
	if (flags & AZO_CALCULATE_FLAG_OVERFLOW) {
		EXCEPTION_THROW_MASKED(AZO_EXCEPTION_INTEGER_OVERFLOW, AZO_INTR_INTEGER_OVERFLOW_MASK);
	}
	return ip + 1;
}

static const unsigned char *
interpret_PUSH_FLAGS (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	/* A flags word is a defer handle with len == 0: rewind paths restore it */
	AZODeferHandle handle = { .flags = intr->flags, .len = 0 };
	azo_stack_push_instance (&intr->stack, &azo_defer_handle_class->impl, &handle);
	return ip + 1;
}

/*
 * SET_FLAGS_MASK U32:AND U32:OR
 * flags = (flags & AND) | OR
 */
static const unsigned char *
interpret_SET_FLAGS_MASK (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	uint32_t and_mask, or_mask;
	memcpy (&and_mask, ip + 1, 4);
	memcpy (&or_mask, ip + 5, 4);
	intr->flags = (intr->flags & and_mask) | or_mask;
	return ip + 9;
}

static const unsigned char *
interpret_STORE_FLAGS (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	CHECK_UNDERFLOW(1);
	const AZValue *val = azo_stack_value_bw (&intr->stack, 0);
	intr->flags = val->uint32_v;
	azo_stack_pop (&intr->stack, 1);
	return ip + 1;
}

static const unsigned char *
interpret_CONJUGATE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	CHECK_UNDERFLOW(1);
	unsigned int type = azo_stack_type_bw (&intr->stack, 0);
	CHECK((type == AZ_TYPE_COMPLEX_FLOAT) || (type == AZ_TYPE_COMPLEX_DOUBLE), AZ_EXCEPTION_INVALID_TYPE);
	AZValue *val = azo_stack_value_bw (&intr->stack, 0);
	switch (type) {
	case AZ_TYPE_COMPLEX_FLOAT:
		val->cfloat_v.i = -val->cfloat_v.i;
		break;
	case AZ_TYPE_COMPLEX_DOUBLE:
		val->cdouble_v.i = -val->cdouble_v.i;
		break;
	}
	return ip + 1;
}

static const unsigned char *
interpret_BITWISE_NOT (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	CHECK_UNDERFLOW(1);
	unsigned int type = azo_stack_type_bw (&intr->stack, 0);
	CHECK(AZ_TYPE_IS_INTEGRAL(type), AZ_EXCEPTION_INVALID_TYPE);
	AZValue *val = azo_stack_value_bw (&intr->stack, 0);
	val->uint64_v = ~val->int64_v;
	return ip + 1;
}

static const unsigned char *
interpret_LOGICAL_BINARY (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	AZValue *lhs, *rhs;
	CHECK_TYPE_EXACT(0, AZ_TYPE_BOOLEAN);
	CHECK_TYPE_EXACT(1, AZ_TYPE_BOOLEAN);
	lhs = azo_stack_value_bw (&intr->stack, 1);
	rhs = azo_stack_value_bw (&intr->stack, 0);
	if (*ip == AZO_TC_LOGICAL_AND) {
		lhs->boolean_v = lhs->boolean_v && rhs->boolean_v;
	} else {
		lhs->boolean_v = lhs->boolean_v || rhs->boolean_v;
	}
	azo_stack_pop (&intr->stack, 1);
	return ip + 1;
}

static const uint8_t *
interpret_binary_typed_calculate (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip, unsigned int operation)
{
	unsigned int type = AZ_TYPE_FROM_INDEX(ip[1]);
	CHECK_TYPE_EXACT(0, type);
	CHECK_TYPE_EXACT(1, type);
	CHECK_UNDERFLOW(2);
	const AZValue *lhs = azo_stack_value_bw (&intr->stack, 1);
	const AZValue *rhs = azo_stack_value_bw (&intr->stack, 0);
	AZValue result;
	unsigned int flags = 0;
	unsigned int mode = (intr->flags & AZO_INTR_FLAG_WRAP) ? AZO_CALCULATE_MODE_WRAP : AZO_CALCULATE_MODE_SATURATE;
	unsigned int result_code = azo_calculate_typed (mode, type, lhs, rhs, operation, &result, &flags);
	if (result_code == AZO_CALCULATE_INVALID_TYPE) EXCEPTION_THROW (AZ_EXCEPTION_INVALID_TYPE);
	if (result_code == AZO_CALCULATE_DIVIDE_BY_ZERO) EXCEPTION_THROW (AZO_EXCEPTION_DIVIDE_BY_ZERO);
	if (flags & AZO_CALCULATE_FLAG_MAGNITUDE) {
		EXCEPTION_THROW_MASKED(AZO_EXCEPTION_CHANGE_OF_MAGNITUDE, AZO_INTR_CHANGE_OF_MAGNITUDE_MASK);
	}
	if (flags & AZO_CALCULATE_FLAG_OVERFLOW) {
		EXCEPTION_THROW_MASKED(AZO_EXCEPTION_INTEGER_OVERFLOW, AZO_INTR_INTEGER_OVERFLOW_MASK);
	}
	if (flags & AZO_CALCULATE_FLAG_NON_FINITE) {
		EXCEPTION_THROW_MASKED(AZO_EXCEPTION_NOT_FINITE, AZO_INTR_NOT_FINITE_MASK);
	}
	/* Replace both operands with the result */
	azo_stack_pop (&intr->stack, 2);
	azo_stack_push_value (&intr->stack, AZ_IMPL_FROM_TYPE (type), &result);
	return ip + 2;
}

static const unsigned char *
interpret_ADD_TYPED (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	return interpret_binary_typed_calculate (intr, ictx, ip, AZO_TERM_ARITHMETIC_PLUS);
}

static const unsigned char *
interpret_binary_calculate (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip, unsigned int operation)
{
	CHECK_UNDERFLOW(2);
	const AZValue *lhs = azo_stack_value_bw (&intr->stack, 1);
	unsigned int lhs_type = azo_stack_type_bw (&intr->stack, 1);
	const AZValue *rhs = azo_stack_value_bw (&intr->stack, 0);
	unsigned int rhs_type = azo_stack_type_bw (&intr->stack, 0);
	AZValue result;
	unsigned int result_type;
	unsigned int flags;
	unsigned int mode = (intr->flags & AZO_INTR_FLAG_WRAP) ? AZO_CALCULATE_MODE_WRAP : AZO_CALCULATE_MODE_SATURATE;
	unsigned int result_code = azo_calculate_binary (mode, lhs_type, lhs, rhs_type, rhs, operation, &result_type, &result, &flags);
	if (result_code == AZO_CALCULATE_INVALID_TYPE) EXCEPTION_THROW (AZ_EXCEPTION_INVALID_TYPE);
	if (result_code == AZO_CALCULATE_DIVIDE_BY_ZERO) EXCEPTION_THROW (AZO_EXCEPTION_DIVIDE_BY_ZERO);
	if (flags & AZO_CALCULATE_FLAG_MAGNITUDE) {
		EXCEPTION_THROW_MASKED(AZO_EXCEPTION_CHANGE_OF_MAGNITUDE, AZO_INTR_CHANGE_OF_MAGNITUDE_MASK);
	}
	if (flags & AZO_CALCULATE_FLAG_OVERFLOW) {
		EXCEPTION_THROW_MASKED(AZO_EXCEPTION_INTEGER_OVERFLOW, AZO_INTR_INTEGER_OVERFLOW_MASK);
	}
	if (flags & AZO_CALCULATE_FLAG_NON_FINITE) {
		EXCEPTION_THROW_MASKED(AZO_EXCEPTION_NOT_FINITE, AZO_INTR_NOT_FINITE_MASK);
	}
	/* Replace both operands with the result */
	azo_stack_pop (&intr->stack, 2);
	azo_stack_push_value (&intr->stack, AZ_IMPL_FROM_TYPE (result_type), &result);
	return ip + 1;
}

static const unsigned char *
interpret_ADD (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	return interpret_binary_calculate (intr, ictx, ip, AZO_TERM_ARITHMETIC_PLUS);
}

static const uint8_t *
interpret_SUBTRACT_TYPED (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	return interpret_binary_typed_calculate (intr, ictx, ip, AZO_TERM_ARITHMETIC_MINUS);
}

static const uint8_t *
interpret_SUBTRACT (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	return interpret_binary_calculate (intr, ictx, ip, AZO_TERM_ARITHMETIC_MINUS);
}

/* Increment/decrement: [value] -> [value ± 1] preserving the value's own type.
 * The operation computes exactly like ADD/SUBTRACT with the int32 literal 1
 * and then converts the promoted result back to the operand type, so small
 * integer types, overflow and non-finite are handled the same way as in
 * assignment (x = x + 1) - and the type of a typed lvalue never changes
 * behind its back */
static const unsigned char *
interpret_INCREMENT (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	CHECK_UNDERFLOW(1);
	unsigned int type = azo_stack_type_bw (&intr->stack, 0);
	const AZValue *val = azo_stack_value_bw (&intr->stack, 0);
	AZValue one;
	one.int32_v = 1;
	AZValue result;
	unsigned int result_type;
	unsigned int flags = 0;
	unsigned int mode = (intr->flags & AZO_INTR_FLAG_WRAP) ? AZO_CALCULATE_MODE_WRAP : AZO_CALCULATE_MODE_SATURATE;
	unsigned int operation = (ip[0] == AZO_TC_INCREMENT) ? AZO_TERM_ARITHMETIC_PLUS : AZO_TERM_ARITHMETIC_MINUS;
	unsigned int result_code = azo_calculate_binary (mode, type, val, AZ_TYPE_INT32, &one, operation, &result_type, &result, &flags);
	if (result_code == AZO_CALCULATE_INVALID_TYPE) EXCEPTION_THROW (AZ_EXCEPTION_INVALID_TYPE);
	/* Convert the promoted result back to the value's own type */
	if (result_type != type) {
		unsigned int cflags = 0;
		result_code = azo_calculate_convert (mode, type, result_type, &result, &result, &cflags);
		if (result_code == AZO_CALCULATE_INVALID_TYPE) EXCEPTION_THROW (AZ_EXCEPTION_INVALID_TYPE);
		flags |= cflags;
	}
	if (flags & AZO_CALCULATE_FLAG_MAGNITUDE) {
		EXCEPTION_THROW_MASKED(AZO_EXCEPTION_CHANGE_OF_MAGNITUDE, AZO_INTR_CHANGE_OF_MAGNITUDE_MASK);
	}
	if (flags & AZO_CALCULATE_FLAG_OVERFLOW) {
		EXCEPTION_THROW_MASKED(AZO_EXCEPTION_INTEGER_OVERFLOW, AZO_INTR_INTEGER_OVERFLOW_MASK);
	}
	if (flags & AZO_CALCULATE_FLAG_NON_FINITE) {
		EXCEPTION_THROW_MASKED(AZO_EXCEPTION_NOT_FINITE, AZO_INTR_NOT_FINITE_MASK);
	}
	azo_stack_pop (&intr->stack, 1);
	azo_stack_push_value (&intr->stack, AZ_IMPL_FROM_TYPE (type), &result);
	return ip + 1;
}

static const uint8_t *
interpret_MULTIPLY_TYPED (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	return interpret_binary_typed_calculate (intr, ictx, ip, AZO_TERM_ARITHMETIC_STAR);
}

static const uint8_t *
interpret_MULTIPLY (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	return interpret_binary_calculate (intr, ictx, ip, AZO_TERM_ARITHMETIC_STAR);
}

static const uint8_t *
interpret_DIVIDE_TYPED (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	return interpret_binary_typed_calculate (intr, ictx, ip, AZO_TERM_ARITHMETIC_SLASH);
}

static const uint8_t *
interpret_DIVIDE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	return interpret_binary_calculate (intr, ictx, ip, AZO_TERM_ARITHMETIC_SLASH);
}

static const uint8_t *
interpret_MODULO_TYPED (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	return interpret_binary_typed_calculate (intr, ictx, ip, AZO_TERM_ARITHMETIC_PERCENT);
}

static const uint8_t *
interpret_MODULO (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	return interpret_binary_calculate (intr, ictx, ip, AZO_TERM_ARITHMETIC_PERCENT);
}

static const unsigned char *
interpret_binary_shift (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip, unsigned int operation)
{
	CHECK_UNDERFLOW(2);
	unsigned int lhs_type = azo_stack_type_bw (&intr->stack, 1);
	unsigned int rhs_type = azo_stack_type_bw (&intr->stack, 0);
	const AZValue *lhs = azo_stack_value_bw (&intr->stack, 1);
	const AZValue *rhs = azo_stack_value_bw (&intr->stack, 0);
	AZValue result;
	unsigned int result_type;
	unsigned int result_code = azo_calculate_shift (lhs_type, lhs, rhs_type, rhs, operation, &result_type, &result);
	if (result_code == AZO_CALCULATE_INVALID_TYPE) EXCEPTION_THROW (AZ_EXCEPTION_INVALID_TYPE);
	/* Replace both operands with the result */
	azo_stack_pop (&intr->stack, 2);
	azo_stack_push_value (&intr->stack, AZ_IMPL_FROM_TYPE (result_type), &result);
	return ip + 1;
}

static const unsigned char *
interpret_BITWISE_AND (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	return interpret_binary_calculate (intr, ictx, ip, AZO_TERM_ARITHMETIC_AND);
}

static const unsigned char *
interpret_BITWISE_OR (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	return interpret_binary_calculate (intr, ictx, ip, AZO_TERM_ARITHMETIC_OR);
}

static const unsigned char *
interpret_BITWISE_XOR (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	return interpret_binary_calculate (intr, ictx, ip, AZO_TERM_ARITHMETIC_CARET);
}

static const unsigned char *
interpret_SHIFT_LEFT (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	return interpret_binary_shift (intr, ictx, ip, AZO_TERM_ARITHMETIC_SHIFT_LEFT);
}

static const unsigned char *
interpret_SHIFT_RIGHT (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	return interpret_binary_shift (intr, ictx, ip, AZO_TERM_ARITHMETIC_SHIFT_RIGHT);
}

static const unsigned char *
interpret_GET_INTERFACE_IMMEDIATE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	CHECK_UNDERFLOW(1);
	uint32_t type;
	memcpy (&type, ip + 1, 4);
	CHECK(AZ_TYPE_IS_INTERFACE(type), AZ_EXCEPTION_INVALID_TYPE);
	const AZImplementation *impl = azo_stack_impl_bw (&intr->stack, 0);
	if(!impl) EXCEPTION_THROW(AZ_EXCEPTION_NULL_DEREFERENCE);
	void *inst = azo_stack_instance_bw(&intr->stack, 0);
	AZValue if_val;
	const AZImplementation *if_impl = az_instance_get_interface_autobox(impl, inst, type, &if_val);
	if (!if_impl) EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	/* Push the interface handle value (transfers the owned reference if boxed),
	 * then remove the original value underneath */
	azo_stack_push_value_transfer (&intr->stack, if_impl, &if_val);
	azo_stack_remove (&intr->stack, intr->stack.length - 2, 1);
	return ip + 5;
}

/*
 * INVOKE N_ARGS
 *
 * [func : [this], arg1...]
 * [func : [this], arg1..., result]
 * 
 * If the actual signature has n_args - 1 arguments, invoke without the first argument
 */
static const unsigned char *
interpret_INVOKE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	unsigned int pos = ip[1];
	CHECK_UNDERFLOW(pos);
	AZFunctionInstance *func_inst;
	const AZFunctionImplementation *func_impl = (const AZFunctionImplementation *) az_instance_get_interface (azo_stack_impl_bw (&intr->stack, pos), azo_stack_instance_bw (&intr->stack, pos), AZ_TYPE_FUNCTION, (void **) &func_inst);
	if (!func_impl) EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	const AZFunctionSignature *sig = az_function_get_signature (func_impl, func_inst);
	unsigned int n_fixed = AZ_SIGNATURE_N_FIXED_ARGS(sig);
	unsigned int n_actual;
	if (AZ_SIGNATURE_IS_VA_ARGS(sig)) {
		/* Variadic functions accept any count of extra arguments beyond the fixed ones */
		if (pos < n_fixed) EXCEPTION_THROW(AZ_EXCEPTION_SIGNATURE_MISMATCH);
		n_actual = pos;
	} else {
		unsigned int sig_n_args = AZ_SIGNATURE_N_ARGS(sig);
		if (sig_n_args != pos) {
			if ((*ip != AZO_TC_INVOKE_MEMBER) || (pos != (sig_n_args + 1))) {
				EXCEPTION_THROW(AZ_EXCEPTION_SIGNATURE_MISMATCH);
			}
			/* The special case - compiler assigned this value but the function does not expect it */
			fprintf(stderr, "Function expects %u arguments, got %u\n", sig_n_args, pos);
		}
		n_actual = sig_n_args;
	}
	for (unsigned int i = 0; i < n_actual; i++) {
		/* The fixed arguments have their declared types, the extras the tail type */
		unsigned int arg_type = (i < n_fixed) ? AZ_SIGNATURE_ARG_TYPE(sig, i) : AZ_SIGNATURE_VA_ARG_TYPE(sig);
		if (!azo_stack_convert_bw (&intr->stack, n_actual - 1 - i, arg_type)) {
			uint8_t *str = az_instance_to_string_new(AZ_IMPL_FROM_TYPE(AZ_TYPE_FUNCTION_SIGNATURE), (void *) sig);
			fprintf(stderr, "%s\n", str);
			free(str);
			EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
		}
	}
	unsigned int prev = azo_interpreter_push_frame(intr, pos);
	AZOValue64 ret_val = {0};
	/* The argument elements are passed directly from the stack (zero-copy);
	 * n_actual may be smaller than pos if the callee ignores a member 'this' */
	int result = az_function_invoke (func_impl, func_inst, n_actual,
		&intr->stack.elements[intr->stack.length - n_actual], intr->stack.data,
		&ret_val.impl, &ret_val.v.value, AZ_VALUE_MAX_SIZE, &intr->ctx->az_ctx);
	unsigned int new_prev = azo_interpreter_pop_frame(intr, ictx);
	assert(new_prev == prev);
	/* Pop function */
	azo_stack_pop(&intr->stack, 1);
	/* On exception run_code unwinds: the trace records the call ip and the
	 * exception keeps the ip set by its throwing site */
	if(intr->ctx->az_ctx.exc.type) {
		return NULL;
	}
	if (result != AZ_OK) {
		EXCEPTION_THROW(az_get_exception_from_result(result));
	}
	azo_stack_push_value_transfer (&intr->stack, ret_val.impl, &ret_val.v);
	return ip + 2;
}

static const unsigned char *
interpret_RETURN (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	return NULL;
}

static const unsigned char *
interpret_RETURN_VALUE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	CHECK_UNDERFLOW(1);
	az_value_set(azo_stack_impl_bw(&intr->stack, 0), &intr->vals[0].impl, &intr->vals[0].v.value, 64, azo_stack_instance_bw(&intr->stack, 0));
	azo_stack_pop(&intr->stack, 1);
	return NULL;
}

static const uint8_t *
interpret_CLOSURE(AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	uint32_t n_vals;
	memcpy (&n_vals, ip + 1, 4);
	CHECK_UNDERFLOW(n_vals + 1);
	CHECK_TYPE_EXACT(n_vals, AZO_TYPE_PROGRAM);

	AZOProgram *prog = (AZOProgram *) azo_stack_instance_bw(&intr->stack, n_vals);
	AZOCompiledFunction *cfunc = azo_compiled_function_new(prog);
	for (unsigned int i = 0; i < n_vals; i++) {
		const AZImplementation *arg_impl = azo_stack_impl_bw(&intr->stack, n_vals - 1 - i);
		void *arg_inst = azo_stack_instance_bw(&intr->stack, n_vals - 1 - i);
		azo_compiled_function_bind (cfunc, i, arg_impl, arg_inst);
	}
	azo_stack_pop(&intr->stack, n_vals + 1);
	azo_stack_push_instance(&intr->stack, (const AZImplementation *) cfunc->object.klass, cfunc);
	az_object_unref((AZObject *) cfunc);

	return ip + 5;
}

static const unsigned char *
interpret_NEW_ARRAY (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	CHECK_UNDERFLOW(2);
	unsigned int size, el_type;
	AZValueArray *varray;
	AZClass *varray_class;
	/* Signature arg (element type) on top, then the size */
	CHECK(azo_stack_type_bw(&intr->stack, 0) == AZ_TYPE_UINT32, AZ_EXCEPTION_INVALID_TYPE);
	el_type = *((unsigned int *) azo_stack_value_bw (&intr->stack, 0));
	CHECK(azo_stack_type_bw(&intr->stack, 1) == AZ_TYPE_UINT32, AZ_EXCEPTION_INVALID_TYPE);
	size = *((unsigned int *) azo_stack_value_bw (&intr->stack, 1));
	azo_stack_pop (&intr->stack, 2);
	varray = az_value_array_new(el_type, size);
	varray_class = az_type_get_class (AZ_TYPE_VALUE_ARRAY);
	azo_stack_push_instance (&intr->stack, &varray_class->impl, varray);
	az_reference_unref ((AZReferenceClass *) varray_class, &varray->reference);
	return ip + 1;
}

static const unsigned char *
interpret_LOAD_ARRAY_ELEMENT (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	unsigned int idx;
	CHECK_UNDERFLOW(2);
	AZOValue64 val = { 0 };
	const AZImplementation *obj_impl = azo_stack_impl_bw (&intr->stack, 1);
	const AZImplementation *idx_impl = azo_stack_impl_bw (&intr->stack, 0);
	if (!obj_impl || !idx_impl) {
		EXCEPTION_THROW(AZ_EXCEPTION_NULL_DEREFERENCE);
	}
	void *list_inst;
	const AZImplementation *iface_impl;
	/* The value must already be a list view: a naked list interface value or a boxed
	 * interface (normalization to the list interface happens in the generated code) */
	if (obj_impl == &AZBoxedInterfaceKlass.klass.impl) {
		AZBoxedInterface *boxed = (AZBoxedInterface *) azo_stack_instance_bw (&intr->stack, 1);
		iface_impl = boxed->impl;
		list_inst = boxed->inst;
	} else {
		iface_impl = obj_impl;
		list_inst = azo_stack_instance_bw (&intr->stack, 1);
	}
	if (!az_type_is_a (AZ_IMPL_TYPE (iface_impl), AZ_TYPE_LIST)) {
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	}
	AZListImplementation *list_impl = (AZListImplementation *) iface_impl;
	if (!convert_to_u32 (intr, ictx, &idx, idx_impl, azo_stack_value_bw(&intr->stack, 0), ip)) {
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_VALUE);
	}
	if (idx >= az_collection_get_size(&list_impl->collection_impl, list_inst)) {
		EXCEPTION_THROW(AZ_EXCEPTION_OUT_OF_BOUNDS);
	}
	val.impl = az_list_get_element(list_impl, list_inst, idx, &val.v.value, 64);
	azo_stack_pop(&intr->stack, 1);
	azo_stack_push_value_transfer(&intr->stack, val.impl, &val.v);
	return ip + 1;
}

static const unsigned char *
interpret_WRITE_ARRAY_ELEMENT (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	unsigned int idx;
	CHECK_UNDERFLOW(3);
	const AZImplementation *obj_impl = azo_stack_impl_bw (&intr->stack, 2);
	const AZImplementation *idx_impl = azo_stack_impl_bw (&intr->stack, 1);
	if (!obj_impl || !idx_impl) {
		EXCEPTION_THROW(AZ_EXCEPTION_NULL_DEREFERENCE);
	}
	/* Boxed interface: unwrap the stored list view. Other values (concrete list
	 * implementations like value arrays) resolve their list interface directly */
	void *list_inst;
	const AZImplementation *iface_impl;
	if (obj_impl == &AZBoxedInterfaceKlass.klass.impl) {
		AZBoxedInterface *boxed = (AZBoxedInterface *) azo_stack_instance_bw (&intr->stack, 2);
		iface_impl = boxed->impl;
		list_inst = boxed->inst;
	} else {
		iface_impl = az_instance_get_interface (obj_impl, azo_stack_instance_bw (&intr->stack, 2), AZ_TYPE_LIST, &list_inst);
	}
	if (!iface_impl || !az_type_is_a (AZ_IMPL_TYPE (iface_impl), AZ_TYPE_LIST)) {
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	}
	AZListImplementation *list_impl = (AZListImplementation *) iface_impl;
	if (!convert_to_u32 (intr, ictx, &idx, idx_impl, azo_stack_value_bw (&intr->stack, 1), ip)) {
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_VALUE);
	}
	if (idx >= az_collection_get_size (&list_impl->collection_impl, list_inst)) {
		EXCEPTION_THROW(AZ_EXCEPTION_OUT_OF_BOUNDS);
	}
	int result = az_list_set_element (list_impl, list_inst, idx, azo_stack_impl_bw (&intr->stack, 0), azo_stack_instance_bw (&intr->stack, 0));
	if (result != AZ_OK) {
		if (result == AZ_NOT_IMPLEMENTED) {
			/* The list type does not support writing */
			EXCEPTION_THROW(AZ_EXCEPTION_INVALID_ACCESS);
		}
		EXCEPTION_THROW(az_get_exception_from_result (result));
	}
	azo_stack_pop (&intr->stack, 2);
	return ip + 1;
}

static const unsigned char *
interpret_NEW_MAP (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	CHECK_UNDERFLOW(3);
	unsigned int size, key_type, val_type;
	AZHashMap *hmap;
	AZClass *hmap_class;
	/* Signature args (key type then value type) on top, then the size */
	CHECK(azo_stack_type_bw(&intr->stack, 0) == AZ_TYPE_UINT32, AZ_EXCEPTION_INVALID_TYPE);
	val_type = *((unsigned int *) azo_stack_value_bw (&intr->stack, 0));
	CHECK(azo_stack_type_bw(&intr->stack, 1) == AZ_TYPE_UINT32, AZ_EXCEPTION_INVALID_TYPE);
	key_type = *((unsigned int *) azo_stack_value_bw (&intr->stack, 1));
	CHECK(azo_stack_type_bw(&intr->stack, 2) == AZ_TYPE_UINT32, AZ_EXCEPTION_INVALID_TYPE);
	size = *((unsigned int *) azo_stack_value_bw (&intr->stack, 2));
	azo_stack_pop (&intr->stack, 3);
	/* Typed key/value map with default hash/equal, 16-byte key/value slots */
	hmap = az_hash_map_new (NULL, NULL, key_type, val_type, (size < 4) ? 4 : size, 0, 16, 16);
	hmap_class = az_type_get_class (AZ_TYPE_HASH_MAP);
	azo_stack_push_instance (&intr->stack, &hmap_class->impl, hmap);
	az_hash_map_unref (hmap);
	return ip + 1;
}

static const unsigned char *
interpret_LOAD_MAP_ELEMENT (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	CHECK_UNDERFLOW(2);
	AZOValue64 val = { 0 };
	const AZImplementation *obj_impl = azo_stack_impl_bw (&intr->stack, 1);
	const AZImplementation *key_impl = azo_stack_impl_bw (&intr->stack, 0);
	if (!obj_impl || !key_impl) {
		EXCEPTION_THROW(AZ_EXCEPTION_NULL_DEREFERENCE);
	}
	void *obj_inst = azo_stack_instance_bw (&intr->stack, 1);
	/* Unknown subscript: try the list interface first, then the map interface.
	 * az_instance_get_interface unboxes automatically and a non-null result
	 * guarantees the requested interface */
	const AZImplementation *val_impl = NULL;
	void *list_inst;
	const AZImplementation *list_iface = az_instance_get_interface (obj_impl, obj_inst, AZ_TYPE_LIST, &list_inst);
	if (list_iface) {
		AZListImplementation *list_impl = (AZListImplementation *) list_iface;
		unsigned int idx;
		if (!convert_to_u32 (intr, ictx, &idx, key_impl, azo_stack_value_bw(&intr->stack, 0), ip)) {
			EXCEPTION_THROW(AZ_EXCEPTION_INVALID_VALUE);
		}
		if (idx >= az_collection_get_size(&list_impl->collection_impl, list_inst)) {
			EXCEPTION_THROW(AZ_EXCEPTION_OUT_OF_BOUNDS);
		}
		val_impl = az_list_get_element(list_impl, list_inst, idx, &val.v.value, 64);
	} else {
		void *map_inst;
		const AZImplementation *map_iface = az_instance_get_interface (obj_impl, obj_inst, AZ_TYPE_MAP, &map_inst);
		if (!map_iface) {
			EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
		}
		AZMapImplementation *map_impl = (AZMapImplementation *) map_iface;
		val_impl = az_map_lookup (map_impl, (AZMap *) map_inst, key_impl, azo_stack_instance_bw (&intr->stack, 0), &val.v.value, 64);
	}
	/* Replace the key with the value, keeping the container (the caller removes it) */
	azo_stack_pop (&intr->stack, 1);
	if (val_impl) {
		azo_stack_push_value_transfer (&intr->stack, val_impl, &val.v);
	} else {
		azo_stack_push_value (&intr->stack, NULL, NULL);
	}
	return ip + 1;
}

static const unsigned char *
interpret_WRITE_MAP_ELEMENT (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	CHECK_UNDERFLOW(3);
	const AZImplementation *obj_impl = azo_stack_impl_bw (&intr->stack, 2);
	const AZImplementation *key_impl = azo_stack_impl_bw (&intr->stack, 1);
	if (!obj_impl || !key_impl) {
		EXCEPTION_THROW(AZ_EXCEPTION_NULL_DEREFERENCE);
	}
	void *obj_inst = azo_stack_instance_bw (&intr->stack, 2);
	int result = AZ_EXCEPTION_INVALID_TYPE;
	void *list_inst;
	const AZImplementation *list_iface = az_instance_get_interface (obj_impl, obj_inst, AZ_TYPE_LIST, &list_inst);
	if (list_iface) {
		AZListImplementation *list_impl = (AZListImplementation *) list_iface;
		unsigned int idx;
		if (!convert_to_u32 (intr, ictx, &idx, key_impl, azo_stack_value_bw(&intr->stack, 1), ip)) {
			EXCEPTION_THROW(AZ_EXCEPTION_INVALID_VALUE);
		}
		if (idx >= az_collection_get_size(&list_impl->collection_impl, list_inst)) {
			EXCEPTION_THROW(AZ_EXCEPTION_OUT_OF_BOUNDS);
		}
		result = az_list_set_element (list_impl, list_inst, idx, azo_stack_impl_bw (&intr->stack, 0), azo_stack_instance_bw (&intr->stack, 0));
	} else {
		void *map_inst;
		const AZImplementation *map_iface = az_instance_get_interface (obj_impl, obj_inst, AZ_TYPE_MAP, &map_inst);
		if (!map_iface) {
			EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
		}
		AZMapImplementation *map_impl = (AZMapImplementation *) map_iface;
		result = az_map_set (map_impl, (AZMap *) map_inst, key_impl, azo_stack_instance_bw (&intr->stack, 1), azo_stack_impl_bw (&intr->stack, 0), azo_stack_instance_bw (&intr->stack, 0));
	}
	if (result != AZ_OK) {
		if (result == AZ_NOT_IMPLEMENTED) {
			EXCEPTION_THROW(AZ_EXCEPTION_INVALID_ACCESS);
		}
		EXCEPTION_THROW(az_get_exception_from_result (result));
	}
	azo_stack_pop (&intr->stack, 2);
	return ip + 1;
}

/* Iterator for cycle support
 * GET_ITERATOR
 * [collection] -> [collection, iterator, has-elements]
 * The collection value (naked or boxed interface) is normalized to the collection
 * interface; an empty collection yields a NONE iterator */
static const unsigned char *
interpret_GET_ITERATOR (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	CHECK_UNDERFLOW(1);
	const AZImplementation *obj_impl = azo_stack_impl_bw (&intr->stack, 0);
	if (!obj_impl) {
		EXCEPTION_THROW(AZ_EXCEPTION_NULL_DEREFERENCE);
	}
	void *obj_inst = azo_stack_instance_bw (&intr->stack, 0);
	void *coll_inst;
	const AZImplementation *coll_iface = az_instance_get_interface (obj_impl, obj_inst, AZ_TYPE_COLLECTION, &coll_inst);
	if (!coll_iface) {
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	}
	AZValue iter = {0};
	const AZImplementation *iter_impl = az_collection_get_iterator ((AZCollectionImplementation *) coll_iface, (AZCollection *) coll_inst, &iter);
	azo_stack_push_value (&intr->stack, iter_impl, &iter);
	AZValue has;
	has.boolean_v = (iter_impl != NULL);
	azo_stack_push_value (&intr->stack, AZ_IMPL_FROM_TYPE(AZ_TYPE_BOOLEAN), &has);
	return ip + 1;
}

/* GET_ITERATOR_ELEMENT
 * [collection, iterator] -> [collection, iterator, element]
 * The element is left on the stack; the collection and iterator are kept for the
 * following ITERATOR_NEXT */
static const unsigned char *
interpret_GET_ITERATOR_ELEMENT (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	CHECK_UNDERFLOW(2);
	const AZImplementation *obj_impl = azo_stack_impl_bw (&intr->stack, 1);
	const AZImplementation *iter_impl = azo_stack_impl_bw (&intr->stack, 0);
	if (!obj_impl || !iter_impl) {
		EXCEPTION_THROW(AZ_EXCEPTION_NULL_DEREFERENCE);
	}
	void *obj_inst = azo_stack_instance_bw (&intr->stack, 1);
	void *coll_inst;
	const AZImplementation *coll_iface = az_instance_get_interface (obj_impl, obj_inst, AZ_TYPE_COLLECTION, &coll_inst);
	if (!coll_iface) {
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	}
	AZOValue64 val = {0};
	const AZImplementation *val_impl = az_collection_get_element ((AZCollectionImplementation *) coll_iface, (AZCollection *) coll_inst,
		azo_stack_value_bw (&intr->stack, 0), &val.v.value, 64);
	azo_stack_push_value_transfer (&intr->stack, val_impl, &val.v);
	return ip + 1;
}

/* ITERATOR_NEXT
 * [collection, iterator] -> [collection, iterator', more]
 * The iterator is advanced in place; the boolean says whether elements remain */
static const unsigned char *
interpret_ITERATOR_NEXT (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	CHECK_UNDERFLOW(2);
	const AZImplementation *obj_impl = azo_stack_impl_bw (&intr->stack, 1);
	const AZImplementation *iter_impl = azo_stack_impl_bw (&intr->stack, 0);
	if (!obj_impl || !iter_impl) {
		EXCEPTION_THROW(AZ_EXCEPTION_NULL_DEREFERENCE);
	}
	void *obj_inst = azo_stack_instance_bw (&intr->stack, 1);
	void *coll_inst;
	const AZImplementation *coll_iface = az_instance_get_interface (obj_impl, obj_inst, AZ_TYPE_COLLECTION, &coll_inst);
	if (!coll_iface) {
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	}
	const AZImplementation *more_impl = az_collection_iterator_next ((AZCollectionImplementation *) coll_iface, (AZCollection *) coll_inst,
		azo_stack_value_bw (&intr->stack, 0));
	AZValue more;
	more.boolean_v = (more_impl != NULL);
	azo_stack_push_value (&intr->stack, AZ_IMPL_FROM_TYPE(AZ_TYPE_BOOLEAN), &more);
	return ip + 1;
}

static const unsigned char *
interpret_NEW_SET (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	CHECK_UNDERFLOW(2);
	unsigned int size, el_type;
	AZHashSet *hset;
	AZClass *hset_class;
	/* Signature arg (element type) on top, then the size */
	CHECK(azo_stack_type_bw(&intr->stack, 0) == AZ_TYPE_UINT32, AZ_EXCEPTION_INVALID_TYPE);
	el_type = *((unsigned int *) azo_stack_value_bw (&intr->stack, 0));
	CHECK(azo_stack_type_bw(&intr->stack, 1) == AZ_TYPE_UINT32, AZ_EXCEPTION_INVALID_TYPE);
	size = *((unsigned int *) azo_stack_value_bw (&intr->stack, 1));
	azo_stack_pop (&intr->stack, 2);
	hset = az_hash_set_new (NULL, NULL, el_type, (size < 3) ? 3 : size, az_hash_set_get_seed (), 0);
	if (!hset) EXCEPTION_THROW(AZ_EXCEPTION_OUT_OF_MEMORY);
	hset_class = az_type_get_class (AZ_TYPE_HASH_SET);
	azo_stack_push_instance (&intr->stack, &hset_class->impl, hset);
	az_hash_set_unref (hset);
	return ip + 1;
}

static const unsigned char *
interpret_WRITE_SET_ELEMENT (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	CHECK_UNDERFLOW(2);
	const AZImplementation *obj_impl = azo_stack_impl_bw (&intr->stack, 1);
	const AZImplementation *el_impl = azo_stack_impl_bw (&intr->stack, 0);
	if (!obj_impl || !el_impl) {
		EXCEPTION_THROW(AZ_EXCEPTION_NULL_DEREFERENCE);
	}
	void *set_inst;
	const AZImplementation *set_iface = az_instance_get_interface (obj_impl, azo_stack_instance_bw (&intr->stack, 1), AZ_TYPE_SET, &set_inst);
	if (!set_iface) {
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	}
	int result = az_set_add ((AZSetImplementation *) set_iface, set_inst, el_impl, azo_stack_instance_bw (&intr->stack, 0));
	if (result != AZ_OK) {
		if (result == AZ_NOT_IMPLEMENTED) {
			EXCEPTION_THROW(AZ_EXCEPTION_INVALID_ACCESS);
		}
		EXCEPTION_THROW(az_get_exception_from_result (result));
	}
	azo_stack_pop (&intr->stack, 1);
	return ip + 1;
}

/* Instance, String -> Value */

static const unsigned char *
interpret_GET_PROPERTY (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	const AZImplementation *impl;
	void *inst;
	AZString *key;
	CHECK_TYPE_EXACT(0, AZ_TYPE_STRING);
	CHECK_UNDERFLOW(2);
	key = (AZString *) azo_stack_instance_bw (&intr->stack, 0);
	impl = azo_stack_impl_bw (&intr->stack, 1);
	if (!impl) {
		EXCEPTION_THROW(AZ_EXCEPTION_NULL_DEREFERENCE);
	}
	inst = azo_stack_instance_bw (&intr->stack, 1);
	if (impl == &AZBoxedInterfaceKlass.klass.impl) {
		az_boxed_interface_unbox(&impl, &inst);
	}
	intr->vals[0].impl = NULL;
	/* fixme: We should support class properties on null objects probably */
	if (!inst) {
		EXCEPTION_THROW(AZ_EXCEPTION_NULL_DEREFERENCE);
	}
	/* Try simple property */
	if (az_get_property_by_key (0, impl, inst, key->str, &intr->vals[0].impl, &intr->vals[0].v.value, 64) == AZ_OK) {
		/* Ordinary property */
		azo_stack_pop (&intr->stack, 2);
		azo_stack_push_value_transfer (&intr->stack, intr->vals[0].packed_val.impl, &intr->vals[0].packed_val.v);
		return ip + 1;
	}
	/* Try interface */
	if ((intr->vals[0].impl = azo_context_lookup (intr->ctx, key, &intr->vals[0].v.value, 64)) && (AZ_IMPL_TYPE(intr->vals[0].impl) == AZ_TYPE_CLASS)) {
		AZClass *klass = (AZClass *) intr->vals[0].packed_val.v.block;
		if ((AZ_CLASS_FLAGS(klass) & AZ_FLAG_INTERFACE) && az_type_implements (AZ_IMPL_TYPE(impl), AZ_CLASS_TYPE(klass))) {
			/* fixme: Implement nested interfacing (by overriding boxed iface) */
			AZValue if_val;
			const AZImplementation *if_impl = az_instance_get_interface_autobox (impl, inst, AZ_CLASS_TYPE(klass), &if_val);
			if (if_impl) {
				azo_stack_pop (&intr->stack, 2);
				/* Transfers the owned reference if boxed */
				azo_stack_push_value_transfer (&intr->stack, if_impl, &if_val);
				return ip + 1;
			}
		}
	}
	/* Try static property */
	if (AZ_IMPL_TYPE(impl) == AZ_TYPE_CLASS) {
		AZClass *klass = (AZClass *) inst;
		AZPropertyDef def;
		int idx = az_lookup_property (0, &klass->impl, NULL, key, &def);
		if (idx >= 0) {
			AZField *field = &az_type_get_head_class (def.def_type)->props_self[idx];
			if (AZ_FIELD_SPEC(field) == AZ_FIELD_INSTANCE) {
				/* Field is instance */
			} else {
				if (az_get_property_by_id (0, &def, idx, &intr->vals[0].impl, &intr->vals[0].v.value, 64) == AZ_OK) {
					azo_stack_pop (&intr->stack, 2);
					azo_stack_push_value_transfer (&intr->stack, intr->vals[0].impl, &intr->vals[0].v);
					return ip + 1;
				} else {
					/* Field is not readable */
				}
			}
		}
	}
	azo_stack_pop (&intr->stack, 2);
	azo_stack_push_value (&intr->stack, NULL, NULL);
	return ip + 1;
}

/* Instance, String, Arguments -> Instance, String, Arguments, Function | null */

static const unsigned char *
interpret_GET_FUNCTION (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	unsigned int n_args = ip[1];
	CHECK_TYPE_EXACT(n_args, AZ_TYPE_STRING);
	CHECK_UNDERFLOW(n_args + 2);
	unsigned int arg_types[32];
	for (unsigned int i = 0; i < n_args; i++) {
		if (i >= 32) break;
		arg_types[i] = azo_stack_type_bw (&intr->stack, n_args - 1 - i);
	}
	/* fixme: Whether to ignore return type or not should depend on calling context */
	const AZFunctionSignature *sig = az_function_signature_new(0, AZ_TYPE_NONE, n_args, arg_types);
	AZString *key = (AZString *) azo_stack_instance_bw (&intr->stack, n_args);
	const AZImplementation *impl = azo_stack_impl_bw (&intr->stack, n_args + 1);
	if (!impl) {
		EXCEPTION_THROW(AZ_EXCEPTION_NULL_DEREFERENCE);
	}
	AZOValue64 val;
	/* az_get_function_by_key honors the type-capture frontend: a hidden-receiver
	 * method (specialized get/set) gets an AZSpecializedMethod proxy that prepends
	 * the query typecode at invoke. type 0 lets the instance supply its signature
	 * (az_instance_get_signature), so the specialization follows the instance type. */
	if (az_get_function_by_key (0, impl, azo_stack_instance_bw (&intr->stack, n_args + 1), key->str, sig->sig_type, &val.impl, &val.v.value, 64) == AZ_OK) {
		azo_stack_push_value_transfer (&intr->stack, val.impl, &val.v.value);
		return ip + 2;
	}
	azo_stack_push_value (&intr->stack, NULL, NULL);
	return ip + 2;
}

static const unsigned char *
interpret_SET_PROPERTY (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	unsigned int result = 0;
	/* INSTANCE STRING VALUE */
	CHECK_TYPE_EXACT(1, AZ_TYPE_STRING);
	CHECK_UNDERFLOW(3);
	AZString *key = (AZString *) azo_stack_instance_bw (&intr->stack, 1);
	const AZImplementation *impl = azo_stack_impl_bw (&intr->stack, 2);
	if (!impl) {
		EXCEPTION_THROW(AZ_EXCEPTION_NULL_DEREFERENCE);
	}
	void *inst = azo_stack_instance_bw (&intr->stack, 2);
	if (impl == &AZBoxedInterfaceKlass.klass.impl) {
		az_boxed_interface_unbox(&impl, &inst);
	}
	AZClass *klass = AZ_CLASS_FROM_IMPL(impl);
	AZPropertyDef def;
	int idx = az_lookup_property (0, impl, inst, key, &def);
	if (idx >= 0) {
		AZField *prop = &az_type_get_head_class (def.def_type)->props_self[idx];
		/* The declared type specialized against the query */
		unsigned int spec_type = az_type_specialize (prop->type, def.def_type);
		unsigned int type = azo_stack_type_bw (&intr->stack, 0);
		if (!type && (AZ_TYPE_IS_REFERENCE(spec_type) || AZ_TYPE_IS_INTERFACE(spec_type))) {
			result = !az_set_property_by_id(&def, idx, NULL, NULL);
			if (result) {
				EXCEPTION_THROW(AZ_EXCEPTION_INVALID_VALUE);
			}
		} else if (!az_type_is_assignable_to (type, spec_type)) {
			/* fixme: No need for double copy, unless we want to use packed value conversion */
			intr->vals[0].impl = NULL;
			intr->vals[1].impl = NULL;
			az_packed_value_set_from_impl_value (&intr->vals[0].packed_val, azo_stack_impl_bw (&intr->stack, 0), azo_stack_value_bw (&intr->stack, 0));
			if (az_packed_value_convert (&intr->vals[1].packed_val, intr->vals[0].packed_val.impl, &intr->vals[0].packed_val.v, spec_type, AZ_CONVERT_CONDITIONAL) != AZ_CONVERSION_FAILED) {
				const AZImplementation *val_impl;
				void *val_inst = az_value_get_inst (intr->vals[1].packed_val.impl, &intr->vals[1].packed_val.v, &val_impl);
				result = !az_set_property_by_id (&def, idx, val_impl, val_inst);
				az_packed_value_clear (&intr->vals[1].packed_val);
			} else {
				EXCEPTION_THROW(AZ_EXCEPTION_INVALID_VALUE);
			}
			az_packed_value_clear (&intr->vals[0].packed_val);
		} else {
			result = !az_set_property_by_id (&def, idx, azo_stack_impl_bw (&intr->stack, 0), azo_stack_instance_bw (&intr->stack, 0));
			if (!result) {
				EXCEPTION_THROW(AZ_EXCEPTION_INVALID_VALUE);
			}
		}
	} else {
		//7azo_exception_set (&intr->exc, AZ_EXCEPTION_NOT_FOUND, 1UL << AZ_EXCEPTION_NOT_FOUND, ip);
		//return NULL;
	}
	if (result) azo_stack_pop (&intr->stack, 3);
	azo_stack_push_value (&intr->stack, (AZImplementation *) az_type_get_class (AZ_TYPE_BOOLEAN), &result);
	return ip + 1;
}

/*
 * SET_MEMBER_PROPERTY
 * [instance, key, value]
 *
 * A this-captured lambda is being stored into a property. The lambda's signature
 * is checked against the property's declared function signature: an exact match
 * is a plain store, a match of the lambda against the signature with its leading
 * receiver argument elided rewrites the lambda's signature to the full member
 * form and sets the skip-receiver flag, so later member calls (which pass the
 * receiver) invoke the lambda body without it (the receiver is already captured
 * as this). A match of neither fails with INVALID_TYPE.
 */

static const unsigned char *
interpret_SET_MEMBER_PROPERTY (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	/* INSTANCE STRING VALUE */
	CHECK_TYPE_EXACT(1, AZ_TYPE_STRING);
	CHECK_UNDERFLOW(3);
	unsigned int result = 0;
	AZString *key = (AZString *) azo_stack_instance_bw (&intr->stack, 1);
	const AZImplementation *impl = azo_stack_impl_bw (&intr->stack, 2);
	if (!impl) {
		EXCEPTION_THROW(AZ_EXCEPTION_NULL_DEREFERENCE);
	}
	void *inst = azo_stack_instance_bw (&intr->stack, 2);
	if (impl == &AZBoxedInterfaceKlass.klass.impl) {
		az_boxed_interface_unbox(&impl, &inst);
	}
	AZPropertyDef def;
	int idx = az_lookup_property (0, impl, inst, key, &def);
	if (idx < 0) {
		/* Not found: leave the inputs for the caller (property-or-attribute chains
		 * fall through to the attribute path) and report failure */
		azo_stack_push_value (&intr->stack, (AZImplementation *) az_type_get_class (AZ_TYPE_BOOLEAN), &(unsigned int) { 0 });
		return ip + 1;
	}
	AZField *prop = &az_type_get_head_class (def.def_type)->props_self[idx];
	unsigned int spec_type = az_type_specialize (prop->type, def.def_type);
	const AZImplementation *val_impl = azo_stack_impl_bw (&intr->stack, 0);
	void *val_inst = azo_stack_instance_bw (&intr->stack, 0);
	if (val_impl == &AZBoxedValueKlass.klass.impl) {
		AZBoxedValue *boxed = (AZBoxedValue *) val_inst;
		val_impl = &boxed->klass->impl;
		val_inst = &boxed->val;
	}
	if (val_impl && (AZ_IMPL_TYPE (val_impl) == AZO_TYPE_COMPILED_FUNCTION)) {
		/* The assigned value is a compiled closure: only its function signature
		 * can be rewritten, so the member-form adaptation applies to it alone */
		AZOCompiledFunction *cfunc = (AZOCompiledFunction *) val_inst;
		const AZFunctionSignature *closure_sig = cfunc->signature;
		if (AZ_TYPE_IS_SIGNATURE (spec_type)) {
			const AZFunctionSignature *slot_sig = az_signature_from_type (spec_type);
			if (slot_sig && az_function_signature_is_assignable_to (closure_sig, slot_sig, 1)) {
				/* Exact (or assignable) match - store as is */
				result = !az_set_property_by_id (&def, idx, val_impl, val_inst);
			} else if (slot_sig && (AZ_SIGNATURE_N_ARGS (slot_sig) == AZ_SIGNATURE_N_ARGS (closure_sig) + 1) &&
				az_function_signature_is_assignable_to (closure_sig, az_signature_from_type (az_signature_elide_receiver (spec_type)), 1)) {
				/* Member form: the slot takes the receiver plus the lambda's arguments.
				 * Rewrite the closure's signature to the full member signature and mark
				 * it to skip the receiver at invoke (this is already captured) */
				unsigned int arg_types[32];
				unsigned int n = AZ_SIGNATURE_N_ARGS (slot_sig);
				if (n < 32) {
					for (unsigned int i = 0; i < n; i++) arg_types[i] = AZ_SIGNATURE_ARG_TYPE (slot_sig, i);
					cfunc->signature = az_function_signature_new (0, AZ_SIGNATURE_RET_TYPE (slot_sig), n, arg_types);
					cfunc->flags |= AZO_COMPILED_FUNCTION_FLAG_SKIP_RECEIVER;
					result = !az_set_property_by_id (&def, idx, val_impl, val_inst);
				} else {
					EXCEPTION_THROW(AZ_EXCEPTION_INVALID_VALUE);
				}
			} else {
				EXCEPTION_THROW(AZ_EXCEPTION_INVALID_VALUE);
			}
		} else {
			result = !az_set_property_by_id (&def, idx, val_impl, val_inst);
		}
	} else {
		/* Not a closure - plain store */
		result = !az_set_property_by_id (&def, idx, val_impl, val_inst);
	}
	if (!result) {
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_VALUE);
	}
	azo_stack_pop (&intr->stack, 3);
	azo_stack_push_value (&intr->stack, (AZImplementation *) az_type_get_class (AZ_TYPE_BOOLEAN), &result);
	return ip + 1;
}

/* Class, String -> Value */

/* Class, String, Arguments -> Class, String, Arguments, Function | null */

static const unsigned char *
interpret_GET_STATIC_FUNCTION (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	unsigned int n_args = ip[1];
	uint32_t type;
	memcpy (&type, ip + 2, 4);
	CHECK_TYPE_EXACT(n_args + 1, AZ_TYPE_CLASS);
	CHECK_TYPE_EXACT(n_args, AZ_TYPE_STRING);
	AZClass *klass = (AZClass *) azo_stack_instance_bw (&intr->stack, n_args + 1);
	AZString *key = (AZString *) azo_stack_instance_bw (&intr->stack, n_args);
	unsigned int arg_types[32];
	for (unsigned int i = 0; i < n_args; i++) {
		if (i >= 32) break;
		arg_types[i] = azo_stack_type_bw (&intr->stack, n_args - 1 - i);
	}
	const AZFunctionSignature *sig = az_function_signature_new(0, AZ_TYPE_ANY, n_args, arg_types);
	AZOValue64 val;
	/* az_get_function_by_key honors the type-capture frontend: for a hidden-receiver
	 * slot (the specialized 'new') it binds the query type into an AZSpecializedMethod
	 * proxy that prepends the receiver at invoke, so the arity is the call shape */
	if (az_get_function_by_key (type, &klass->impl, NULL, key->str, sig->sig_type, &val.impl, &val.v.value, 64) == AZ_OK) {
		azo_stack_push_value_transfer (&intr->stack, val.impl, &val.v.value);
		return ip + 6;
	}
	azo_stack_push_value (&intr->stack, NULL, NULL);
	return ip + 6;
}

static const unsigned char *
interpret_GET_ATTRIBUTE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const unsigned char *ip)
{
	CHECK_TYPE_EXACT(0, AZ_TYPE_STRING);
	CHECK_UNDERFLOW(2);
	const AZImplementation *impl = azo_stack_impl_bw(&intr->stack, 1);
	void *inst = azo_stack_instance_bw(&intr->stack, 1);
	AZString *key = (AZString *) azo_stack_instance_bw (&intr->stack, 0);
	/* fixme: Compiler should resolve interfaces */
	void *attrd_inst;
	const AZAttribDictImplementation *attrd_impl = (const AZAttribDictImplementation *) az_instance_get_interface (impl, inst, AZ_TYPE_ATTRIBUTE_DICT, &attrd_inst);
	if (!attrd_impl) {
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	}
	unsigned int flags;
	intr->vals[0].impl = az_attrib_dict_lookup (attrd_impl, attrd_inst, key, &intr->vals[0].v.value, 64, &flags);
	azo_stack_pop (&intr->stack, 2);
	azo_stack_push_value_transfer (&intr->stack, intr->vals[0].impl, &intr->vals[0].v);
	return ip + 1;
}

/**
 * @brief Set value in dictionary
 * 
 * SET_ATTRIBUTE
 * [instance, key, value]
 * []
 * 
 * Throws INVALID_TYPE if instance is not dictionary
 * Throws INVALID_VALUE if attribute cannot be set
 */
static const unsigned char *
interpret_SET_ATTRIBUTE (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
	CHECK_TYPE_EXACT(1, AZ_TYPE_STRING);
	CHECK_UNDERFLOW(3);
	CHECK(az_type_implements(azo_stack_type_bw(&intr->stack, 2), AZ_TYPE_ATTRIBUTE_DICT), AZ_EXCEPTION_INVALID_TYPE);
	AZString *key = (AZString *) azo_stack_instance_bw (&intr->stack, 1);
	void *attrd_inst;
	const AZAttribDictImplementation *attrd_impl = (const AZAttribDictImplementation *) az_instance_get_interface (azo_stack_impl_bw (&intr->stack, 2), azo_stack_instance_bw (&intr->stack, 2), AZ_TYPE_ATTRIBUTE_DICT, &attrd_inst);
	if (!attrd_impl) {
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_TYPE);
	}
	const AZImplementation *val_impl = azo_stack_impl_bw (&intr->stack, 0);
	void *val_inst = azo_stack_instance_bw (&intr->stack, 0);
	if (az_attrib_dict_set (attrd_impl, attrd_inst, key, val_impl, val_inst, 0) != AZ_OK) {
		EXCEPTION_THROW(AZ_EXCEPTION_INVALID_VALUE);
	}
	azo_stack_pop (&intr->stack, 3);
	return ip + 1;
}

/* End new stack methods */

const uint8_t *
azo_interpreter_interpret_tc (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ip)
{
switch (*ip) {
	case AZO_TC_EXCEPTION:
		ip = interpret_EXCEPTION (intr, ictx, ip);
		break;
	case AZO_TC_THROW:
			ip = interpret_THROW (intr, ictx, ip);
			break;
		case AZO_TC_EXCEPTION_IF_TYPE_IS_NOT:
			ip = interpret_type_EXCEPTION (intr, ictx, ip);
			break;
		case AZO_TC_EXCEPTION_IF_NOT_ASSIGNABLE_IMMEDIATE:
			ip = interpret_exception_if_not_assignable (intr, ictx, ip);
			break;

#ifdef AZO_TC_HAS_DEBUG
		case AZO_TC_DEBUG_STACK:
		case AZO_TC_DEBUG_STR:
			ip = interpret_DEBUG (intr, ictx, ip);
			break;
#endif

		/* Stack management */
		case AZO_TC_POP:
			ip = interpret_POP(intr, ictx, ip);
			break;
		case AZO_TC_REWIND:
			ip = interpret_REWIND(intr, ictx, ip);
			break;
		case AZO_TC_REMOVE:
			ip = interpret_REMOVE (intr, ictx, ip);
			break;
		case AZO_TC_PUSH_EMPTY:
			ip = interpret_PUSH_EMPTY (intr, ictx, ip);
			break;
		case AZO_TC_PUSH_IMMEDIATE:
			ip = interpret_PUSH_IMMEDIATE (intr, ictx, ip);
			break;
		case AZO_TC_PUSH_VALUE:
			ip = interpret_PUSH_VALUE (intr, ictx, ip);
			break;
		case AZO_TC_STORE_VALUE:
			ip = interpret_STORE_VALUE (intr, ictx, ip);
			break;
		case AZO_TC_PUSH_CAPTURE:
			ip = interpret_PUSH_CAPTURE (intr, ictx, ip);
			break;
		case AZO_TC_STORE_CAPTURE:
			ip = interpret_STORE_CAPTURE (intr, ictx, ip);
			break;
		case AZO_TC_JMP_IF_SHARED_SET:
			ip = interpret_JMP_IF_SHARED_SET (intr, ictx, ip);
			break;
		case AZO_TC_JMP_IF_CAPTURE_SET:
			ip = interpret_JMP_IF_CAPTURE_SET (intr, ictx, ip);
			break;
		case AZO_TC_DUPLICATE:
			ip = interpret_DUPLICATE (intr, ictx, ip);
			break;
		case AZO_TC_DUPLICATE_FRAME:
			ip = interpret_DUPLICATE_FRAME (intr, ictx, ip);
			break;
		case AZO_TC_EXCHANGE:
			ip = interpret_EXCHANGE (intr, ictx, ip);
			break;
		case AZO_TC_ROLL:
			ip = interpret_ROLL (intr, ictx, ip);
			break;
		case AZO_TC_EXCHANGE_FRAME:
			ip = interpret_EXCHANGE_FRAME (intr, ictx, ip);
			break;
		case AZO_TC_DEBUG_CHECK_STACK:
			ip = interpret_DEBUG_CHECK_STACK (intr, ictx, ip);
			break;
		case AZO_TC_CLEAR_FRAME:
			ip = interpret_CLEAR_FRAME (intr, ictx, ip);
			break;
		case AZO_TC_VA_LEN:
			ip = interpret_VA_LEN (intr, ictx, ip);
			break;
		case AZO_TC_VA_ELEMENT:
			ip = interpret_VA_ELEMENT (intr, ictx, ip);
			break;
		case AZO_TC_PUSH_FLAGS:
			ip = interpret_PUSH_FLAGS (intr, ictx, ip);
			break;
		case AZO_TC_SET_FLAGS_MASK:
			ip = interpret_SET_FLAGS_MASK (intr, ictx, ip);
			break;
		case AZO_TC_STORE_FLAGS:
			ip = interpret_STORE_FLAGS (intr, ictx, ip);
			break;

		/* Type tests */
		case AZO_TC_TYPE_IS:
		case AZO_TC_TYPE_IMPLEMENTS:
			ip = interpret_TYPE (intr, ictx, ip);
			break;
		case AZO_TC_TYPE_EQUALS_IMMEDIATE:
		case AZO_TC_TYPE_IS_IMMEDIATE:
		case AZO_TC_TYPE_IMPLEMENTS_IMMEDIATE:
			ip = interpret_TYPE_IMMEDIATE (intr, ictx, ip);
			break;
		case AZO_TC_TYPE_OF:
		case AZO_TC_TYPE_OF_CLASS:
			ip = interpret_TYPE_OF (intr, ictx, ip);
			break;

		/* Jumps */
		case JMP_32:
			ip = interpret_JMP_32 (intr, ictx, ip);
			break;
		case JMP_32_IF:
		case JMP_32_IF_NOT:
			ip = interpret_JMP_32_COND (intr, ictx, ip);
			break;

		/* Conversions */
		case AZO_TC_PROMOTE:
			ip = interpret_PROMOTE (intr, ictx, ip);
			break;
		case AZO_TC_CONVERT_TYPE:
			ip = interpret_CONVERT_TYPE (intr, ictx, ip);
			break;
		case AZO_TC_CONVERT_TYPE_ASSIGN:
			ip = interpret_CONVERT_TYPE_ASSIGN (intr, ictx, ip);
			break;
		case AZO_TC_CONVERT_TYPE_EXACT:
			ip = interpret_CONVERT_TYPE_EXACT (intr, ictx, ip);
			break;
		case AZO_TC_CAST:
			ip = interpret_CAST (intr, ictx, ip);
			break;

		/* Comparisons */
		case AZO_TC_EQUAL_TYPED:
			ip = interpret_EQUAL_TYPED (intr, ictx, ip);
			break;
		case AZO_TC_EQUAL:
			ip = interpret_EQUAL (intr, ictx, ip);
			break;
		case AZO_TC_IDENTICAL:
			ip = interpret_IDENTICAL (intr, ictx, ip);
			break;
		case AZO_TC_COMPARE_LT_TYPED:
			ip = interpret_COMPARE_LT_TYPED (intr, ictx, ip);
			break;
		case AZO_TC_COMPARE_LE_TYPED:
			ip = interpret_COMPARE_LE_TYPED (intr, ictx, ip);
			break;
		case AZO_TC_COMPARE_GT_TYPED:
			ip = interpret_COMPARE_GT_TYPED (intr, ictx, ip);
			break;
		case AZO_TC_COMPARE_GE_TYPED:
			ip = interpret_COMPARE_GE_TYPED (intr, ictx, ip);
			break;
		case AZO_TC_COMPARE_LT:
			ip = interpret_COMPARE_LT (intr, ictx, ip);
			break;
		case AZO_TC_COMPARE_LE:
			ip = interpret_COMPARE_LE (intr, ictx, ip);
			break;
		case AZO_TC_COMPARE_GT:
			ip = interpret_COMPARE_GT (intr, ictx, ip);
			break;
		case AZO_TC_COMPARE_GE:
			ip = interpret_COMPARE_GE (intr, ictx, ip);
			break;

		case AZO_TC_LOGICAL_NOT:
			ip = interpret_LOGICAL_NOT (intr, ictx, ip);
			break;
		case AZO_TC_NEGATE:
			ip = interpret_NEGATE (intr, ictx, ip);
			break;
		case AZO_TC_CONJUGATE:
			ip = interpret_CONJUGATE (intr, ictx, ip);
			break;
		case AZO_TC_BITWISE_NOT:
			ip = interpret_BITWISE_NOT (intr, ictx, ip);
			break;

		case AZO_TC_LOGICAL_AND:
		case AZO_TC_LOGICAL_OR:
			ip = interpret_LOGICAL_BINARY (intr, ictx, ip);
			break;
		case AZO_TC_ADD_TYPED:
			ip = interpret_ADD_TYPED (intr, ictx, ip);
			break;
		case AZO_TC_SUBTRACT_TYPED:
			ip = interpret_SUBTRACT_TYPED (intr, ictx, ip);
			break;
		case AZO_TC_MULTIPLY_TYPED:
			ip = interpret_MULTIPLY_TYPED (intr, ictx, ip);
			break;
		case AZO_TC_DIVIDE_TYPED:
			ip = interpret_DIVIDE_TYPED (intr, ictx, ip);
			break;
		case AZO_TC_MODULO_TYPED:
			ip = interpret_MODULO_TYPED (intr, ictx, ip);
			break;
		case AZO_TC_ADD:
			ip = interpret_ADD (intr, ictx, ip);
			break;
		case AZO_TC_SUBTRACT:
			ip = interpret_SUBTRACT (intr, ictx, ip);
			break;
		case AZO_TC_MULTIPLY:
			ip = interpret_MULTIPLY (intr, ictx, ip);
			break;
		case AZO_TC_DIVIDE:
			ip = interpret_DIVIDE (intr, ictx, ip);
			break;
		case AZO_TC_MODULO:
			ip = interpret_MODULO (intr, ictx, ip);
			break;
		case AZO_TC_INCREMENT:
		case AZO_TC_DECREMENT:
			ip = interpret_INCREMENT (intr, ictx, ip);
			break;
		case AZO_TC_BITWISE_AND:
			ip = interpret_BITWISE_AND (intr, ictx, ip);
			break;
		case AZO_TC_BITWISE_OR:
			ip = interpret_BITWISE_OR (intr, ictx, ip);
			break;
		case AZO_TC_BITWISE_XOR:
			ip = interpret_BITWISE_XOR (intr, ictx, ip);
			break;
		case AZO_TC_SHIFT_LEFT:
			ip = interpret_SHIFT_LEFT (intr, ictx, ip);
			break;
		case AZO_TC_SHIFT_RIGHT:
			ip = interpret_SHIFT_RIGHT (intr, ictx, ip);
			break;

		case AZO_TC_GET_INTERFACE_IMMEDIATE:
			ip = interpret_GET_INTERFACE_IMMEDIATE (intr, ictx, ip);
			break;
		case AZO_TC_INVOKE:
		case AZO_TC_INVOKE_MEMBER:
			ip = interpret_INVOKE (intr, ictx, ip);
			break;
		case AZO_TC_RETURN:
			ip = interpret_RETURN (intr, ictx, ip);
			break;
		case AZO_TC_RETURN_VALUE:
			ip = interpret_RETURN_VALUE (intr, ictx, ip);
			break;
		case AZO_TC_CLOSURE:
			ip = interpret_CLOSURE (intr, ictx, ip);
			break;

		case NEW_ARRAY:
			ip = interpret_NEW_ARRAY (intr, ictx, ip);
			break;
		case LOAD_ARRAY_ELEMENT:
			ip = interpret_LOAD_ARRAY_ELEMENT (intr, ictx, ip);
			break;
		case WRITE_ARRAY_ELEMENT:
			ip = interpret_WRITE_ARRAY_ELEMENT (intr, ictx, ip);
			break;
		case NEW_MAP:
			ip = interpret_NEW_MAP (intr, ictx, ip);
			break;
		case LOAD_MAP_ELEMENT:
			ip = interpret_LOAD_MAP_ELEMENT (intr, ictx, ip);
			break;
		case WRITE_MAP_ELEMENT:
			ip = interpret_WRITE_MAP_ELEMENT (intr, ictx, ip);
			break;
		case NEW_SET:
			ip = interpret_NEW_SET (intr, ictx, ip);
			break;
		case WRITE_SET_ELEMENT:
			ip = interpret_WRITE_SET_ELEMENT (intr, ictx, ip);
			break;
		case AZO_TC_GET_ITERATOR:
			ip = interpret_GET_ITERATOR (intr, ictx, ip);
			break;
		case AZO_TC_GET_ITERATOR_ELEMENT:
			ip = interpret_GET_ITERATOR_ELEMENT (intr, ictx, ip);
			break;
		case AZO_TC_ITERATOR_NEXT:
			ip = interpret_ITERATOR_NEXT (intr, ictx, ip);
			break;
		case SET_MEMBER_PROPERTY:
			ip = interpret_SET_MEMBER_PROPERTY (intr, ictx, ip);
			break;

		case AZO_TC_GET_PROPERTY:
			ip = interpret_GET_PROPERTY (intr, ictx, ip);
			break;
		case AZO_TC_GET_FUNCTION:
			ip = interpret_GET_FUNCTION (intr, ictx, ip);
			break;
		case AZO_TC_SET_PROPERTY:
			ip = interpret_SET_PROPERTY (intr, ictx, ip);
			break;
		case AZO_TC_GET_STATIC_FUNCTION:
			ip = interpret_GET_STATIC_FUNCTION (intr, ictx, ip);
			break;
		case AZO_TC_GET_ATTRIBUTE:
			ip = interpret_GET_ATTRIBUTE (intr, ictx, ip);
			break;
		case AZO_TC_SET_ATTRIBUTE:
			ip = interpret_SET_ATTRIBUTE (intr, ictx, ip);
			break;

		case NOP:
			ip += 1;
			break;

		default:
			EXCEPTION_THROW(AZO_EXCEPTION_INVALID_OPCODE);
	}
	return ip;
}

void
azo_interpreter_print_exception (AZOInterpreter *intr, AZOInterpreterCtx *ictx, FILE *pf)
{
	unsigned char b[1024];
	unsigned int ip = intr->ctx->exc_ip - ictx->tcode;
	fprintf (pf, "Fatal exception: %s\n", intr->ctx->az_ctx.exc.msg->str);
	azo_debug_print_term (ictx->debug, ip, pf);
	fprintf (pf, "Position: %d %d\n", ip, ictx->tcode[ip]);
	azo_bc_print_instruction (b, 256, ictx->tcode, ip, ictx->tcode_len);
	fprintf (pf, "%s\n", b);
	azo_intepreter_print_stack (intr, pf);
	fprintf (pf, "\n");
}

void
azo_interpreter_run_frame(AZOInterpreter *intr, AZOInterpreterCtx *ictx)
{
	const uint8_t *ipc = ictx->tcode;
	const uint8_t *end = ictx->tcode + ictx->tcode_len;
	assert(!intr->ctx->az_ctx.exc.type);

	azo_interpreter_run_code(intr, ictx, ipc, end);
}

static const uint8_t *
print_stack_element_bw(AZOInterpreter *intr, unsigned int pos, uint8_t *buf, unsigned int buf_len)
{
	if ((pos + 1) > intr->stack.length) {
		arikkei_strncpy(buf, buf_len, (const uint8_t *) "UNDERFLOW");
	} else {
		const AZImplementation *impl = azo_stack_impl_bw(&intr->stack, pos);
		if (!impl) {
			arikkei_strncpy(buf, buf_len, (const uint8_t *) "VOID");
		} else {
			void *inst = azo_stack_instance_bw(&intr->stack, pos);
			unsigned int p = az_instance_to_string(impl, inst, buf, buf_len);
			p += arikkei_strncpy(buf, buf_len - p, (const uint8_t *) " ()");
			p += arikkei_strncpy(buf, buf_len - p, AZ_CLASS_FROM_IMPL(impl)->name);
			p += arikkei_strncpy(buf, buf_len - p, (const uint8_t *) ")");
		}
	}
	return buf;
}

void
azo_intepreter_print_stack (AZOInterpreter *intr, FILE *ofs)
{
	unsigned int i;
	for (i = 0; i < intr->n_frames; i++) {
		unsigned int frame = intr->n_frames - 1 - i;
		unsigned int end = (frame == (intr->n_frames - 1)) ? intr->stack.length : intr->frames[frame + 1].elem_base;
		if (end > intr->frames[frame].elem_base) {
			fprintf (stderr, "Frame %u (%u - %u)\n", frame, intr->frames[frame].elem_base, end - 1);
		} else {
			fprintf (stderr, "Frame %u EMPTY\n", frame);
		}
		azo_stack_print_contents (&intr->stack, intr->frames[frame].elem_base, end, stderr);
	}
}
