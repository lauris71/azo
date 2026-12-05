#ifndef __AZO_INTERPRETER_H__
#define __AZO_INTERPRETER_H__

/*
* A languge implementation based on AZ
*
* Copyright (C) Lauris Kaplinski 2016-2018
*/

typedef struct _AZOInterpreter AZOInterpreter;
typedef struct _AZOInterpreterCtx AZOInterpreterCtx;

#include <stdio.h>

#include <az/packed-value.h>

#include <azo/context.h>
#include <azo/exception.h>
#include <azo/program.h>
#include <azo/stack.h>

#ifdef __cplusplus
extern "C" {
#endif

#define _REGISTER_THIS 0

#define AZO_INTR_FLAG_CHECK_ARGS 1
#define AZO_INTR_FLAG_NO_THROW 2
/* Wrap integer overflow/clamping (vs saturate) when masked */
#define AZO_INTR_FLAG_WRAP 0x8000
/* Masked exceptions are not emitted */
#define AZO_INTR_CHANGE_OF_MAGNITUDE_MASK 0b00000100
#define AZO_INTR_CHANGE_OF_PRECISION_MASK 0b00001000
#define AZO_INTR_NOT_FINITE_MASK          0b00010000
#define AZO_INTR_INTEGER_OVERFLOW_MASK    0b00100000
/* Exceptions masked (suppressed) by default */
#define AZO_INTR_DEFAULT_MASK (AZO_INTR_CHANGE_OF_PRECISION_MASK | AZO_INTR_NOT_FINITE_MASK)

/* 64-byte (impl, value) scratch buffer (the az packed value is 16-byte); the
 * scratch is filled with the az_value_ methods directly at 64-byte capacity */
typedef struct {
	union {
		struct {
			const AZImplementation *impl;
			uint64_t filler;
			AZValue64 v;
		};
		struct {
			AZPackedValue packed_val;
			uint8_t data[48];
		};
	};
} AZOValue64;

/* Frame base: the first element of the frame (may be end of stack) plus the
 * data high-water mark at frame entry (rewind restores both) */
typedef struct _AZOFrameBase {
	unsigned int elem_base;
	unsigned int data_base;
	/* Base of the local variable area (frame slots >= the fixed argument count).
	 * For variadic programs the actual (extra) arguments sit between the fixed
	 * arguments and the locals, so locals = elem_base + n_extra; for non-variadic
	 * programs n_extra = 0 and locals = elem_base. */
	unsigned int locals;
} AZOFrameBase;

struct _AZOInterpreter {
	AZOContext *ctx;

	/* Separate stack of frame bases */
	unsigned int n_frames;
	unsigned int size_frames;
	AZOFrameBase *frames;
	AZOStack stack;
	uint32_t flags;
	/* Scratch area */
	/* vals[0] is used to store return value */
	AZOValue64 vals[2];
};

struct _AZOInterpreterCtx {
	AZOProgram *prog;
	const uint8_t *tcode;
	unsigned int tcode_len;
	AZODataBlock *static_data;
	AZODataBlock *shared_data;
	AZODebugInfo *debug;
};

AZOInterpreter *azo_interpreter_new (AZOContext *ctx);
void interpreter_delete (AZOInterpreter *intr);

/* Print the pending exception with position and stack trace (for unhandled exceptions) */
void azo_interpreter_print_exception (AZOInterpreter *intr, AZOInterpreterCtx *ictx, FILE *pf);

void azo_interpreter_init(AZOInterpreter *intr);

void azo_intepreter_push_instance (AZOInterpreter *intr, const AZImplementation *impl, void *inst);
void azo_intepreter_push_value (AZOInterpreter *intr, const AZImplementation *impl, const AZValue *val);
void azo_intepreter_push_elements (AZOInterpreter *intr, unsigned int n_elements, const AZStoreElement elements[], AZValue data[]);

/**
 * @brief Pushes a new frame to the top of the frame stack
 * 
 * The new frame pointer is set to contain n_elements values from the top of the stack
 * 
 * @param intr the interpreter
 * @param n_elements the number of elements to reserve
 * @return the previous frame pointer
 */
unsigned int azo_interpreter_push_frame (AZOInterpreter *intr, unsigned int n_elements);
/**
 * @brief Pops the current frame and rewinds all it's content
 * 
 * Rewinds all stack values, starting from the top, until the current frame start position.
 * Then decrements the frame counter.
 * 
 * @param intr the interpreter
 * @param ictx the interpreter context
 * @return the previous (new current) frame pointer
 */
unsigned int azo_interpreter_pop_frame (AZOInterpreter *intr, AZOInterpreterCtx *ictx);

const uint8_t *azo_interpreter_interpret_tc (AZOInterpreter *intr, AZOInterpreterCtx *ictx, const uint8_t *ipc);

void azo_interpreter_run_frame(AZOInterpreter *intr, AZOInterpreterCtx *ictx);

void azo_intepreter_print_stack (AZOInterpreter *intr, FILE *ofs);

#ifdef __cplusplus
}
#endif

#endif
