#ifndef __AZO_BYTECODE_H__
#define __AZO_BYTECODE_H__

/*
* A languge implementation based on AZ
*
* Copyright (C) Lauris Kaplinski 2016
*/

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AZO_TC_HAS_DEBUG 1

enum {
	NOP = 0,

	/* EXCEPTION U32:TYPE */
	AZO_TC_EXCEPTION,
	/*
	 * THROW U32:TYPE
	 * Pop payload and message from the stack (message may be none),
	 * set the context exception state and unwind
	 */
	AZO_TC_THROW,
	/*
	 * AZO_TC_EXCEPTION_IF_TYPE_IS_NOT pos type
	 * Throw INVALID_TYPE if element at pos is not type
	 */
	AZO_TC_EXCEPTION_IF_TYPE_IS_NOT,
	/*
	 * AZO_TC_EXCEPTION_IF_NOT_ASSIGNABLE_IMMEDIATE pos type
	 * Throw INVALID_TYPE if element at pos is not assignable to type
	 */
	AZO_TC_EXCEPTION_IF_NOT_ASSIGNABLE_IMMEDIATE,

#ifdef AZO_TC_HAS_DEBUG
	/* DEBUG OP(U32) [STRING] */
	AZO_TC_DEBUG_STACK,
	/* DEBUG u32:LOC */
	AZO_TC_DEBUG_STR,
#endif

	/* Stack management */
	/* POP N(U32) */
	/* Pop and discard last N values from stack */
	AZO_TC_POP,
	/* DISCARD N(U32) */
	/* Pop and discard N elements downwards, calling defer handles */
	AZO_TC_REWIND,
	/* REMOVE FIRST(U32) N(U32) */
	/* Remove and discard N elements downwards, starting from FIRST from the top of stack */
	AZO_TC_REMOVE,
	/* PUSH_EMPTY TYPE(U32) */
	/* Push default value into stack */
	/* Type has to be >= Boolean */
	AZO_TC_PUSH_EMPTY,
	/* PUSH TYPE(U8) VALUE */
	/* Push immediate primitive value into stack */
	/* Size of value is determined by klass->value_size */
	AZO_TC_PUSH_IMMEDIATE,
	/* PUSH_VALUE LOCATION(U32) */
	AZO_TC_PUSH_VALUE,
	AZO_TC_STORE_VALUE,
	AZO_TC_PUSH_CAPTURE,
	AZO_TC_STORE_CAPTURE,
	/**
	 * @brief Pushes a duplicate of an element into stack
	 * 
	 * [val, ...]
	 * DUPLICATE U32:POS
	 * [val, ..., val]
	 */
	AZO_TC_DUPLICATE,
	/* DUPLICATE_FRAME POS(U32) */
	/* Pushes a duplicate of a frame-relative element into stack */
	/**
	 * @brief Pushes a duplicate of a frame-relative element into stack
	 * 
	 * [...; ..., val, ...]
	 * DUPLICATE_FRAME U32:POS
	 * [...; ..., val, ..., val]
	 */
	AZO_TC_DUPLICATE_FRAME,
	/**
	 * @brief Exchanges the stack element with the top of stack
	 * 
	 * [val1, ..., val2]
	 * EXCHANGE U32:POS
	 * [val2, ..., val1]
	 */
	AZO_TC_EXCHANGE,
	/**
	 * @brief Inserts the topmost element in stack into given position
	 * 
	 * [val1, ..., val_n1, val_n]
	 * ROLL U32:POS
	 * [val_n, val1, ..., val_n1]
	 */
	AZO_TC_ROLL,
	/**
	 * @brief Exchanges frame-relative element with the top of stack
	 *
	 * [...; ..., val1, ..., val2]
	 * EXCHANGE_FRAME U32:POS
	 * [...; ..., val2, ..., val1]
	 */
	AZO_TC_EXCHANGE_FRAME,
	/**
	 * @brief Clears frame-relative slots (sets them to none)
	 *
	 * Used at scope exit to release the scope's reserved local slots.
	 * CLEAR_FRAME U32:POS U32:COUNT
	 */
	AZO_TC_CLEAR_FRAME,
	/**
	 * @brief Pushes the current interpreter flags onto the data stack as a uint32
	 * 
	 * PUSH_FLAGS
	 * [..., val] -> [..., val, flags]
	 */
	AZO_TC_PUSH_FLAGS,
	/**
	 * @brief Pops a uint32 from the data stack and writes it to interpreter flags
	 * 
	 * STORE_FLAGS
	 * [..., val, flags] -> [..., val]
	 */
	AZO_TC_STORE_FLAGS,
	/* SET_FLAGS_MASK U32:AND U32:OR: flags = (flags & AND) | OR */
	AZO_TC_SET_FLAGS_MASK,

	/* Type tests */
	/* TEST POS(U8) */
	/* Test whether the element is of certain type */
	AZO_TC_TYPE_IS,
	/* Test whether the element implements certain type */
	AZO_TC_TYPE_IMPLEMENTS,
	/* TEST_IMMEDIATE POS(U8) TYPE(U32) */
	/* Test whether the element is exactly of certain type */
	AZO_TC_TYPE_EQUALS_IMMEDIATE,
	/* Test whether the element is of certain type */
	AZO_TC_TYPE_IS_IMMEDIATE,
	/* Test whether the element implements certain type */
	AZO_TC_TYPE_IMPLEMENTS_IMMEDIATE,
	/**
	 * @brief Get type of value
	 * 
	 * [val, ...]
	 * TYPE_OF u8:POS
	 * [val, ..., type]
	 */
	AZO_TC_TYPE_OF,
	/**
	 * @brief Get type from class
	 * 
	 * [class, ...]
	 * TYPE_OF_CLASS u8:POS
	 * [class, ..., type]
	 */
	AZO_TC_TYPE_OF_CLASS,

	/* Jumps */

	/* JMP_32... RADDR(I32) */
	/* Jump IP + 5 + RADDR */
	JMP_32,
	JMP_32_IF,
	JMP_32_IF_NOT,

	/* PROMOTE POS(U8) */
	/* Promote given element in-place to type specified by stack(0) */
	/* Only arithmetic types are allowed */
	AZO_TC_PROMOTE,
	/* CONVERT TYPE(U32) */
	/* Convert the topmost element in stack to specified type */
	AZO_TC_CONVERT_TYPE,
	/* CONVERT TYPE ASSIGN(U32) */
	/* Convert the topmost element in stack to specified type, throwing
	 * CHANGE_OF_MAGNITUDE if the conversion clamps (implicit assignment) */
	AZO_TC_CONVERT_TYPE_ASSIGN,
	/* CONVERT TYPE EXACT(U32) */
	/* Convert the topmost element in stack to specified type, throwing
	 * CHANGE_OF_PRECISION if the conversion rounds (exact cast qualifier) */
	AZO_TC_CONVERT_TYPE_EXACT,
	/* CAST TYPE(U32) */
	/* Cast the topmost element to specified type without conversion */
	/* Casts are: null -> typed null, type -> supertype, type -> interface*/
	AZO_TC_CAST,

	/* Comparisons */
	/* EQUAL TYPE(U8) */
	/* Allowed types - primitives (boolean...pointer), both elements have to be of the given type */
	/* Replaces the compared elements with the boolean result (azo_compare_equal semantics) */
	AZO_TC_EQUAL_TYPED,
	/* EQUAL */
	/* Allowed types - all, full azo_compare_equal semantics (throws INVALID_TYPE on incomparable types) */
	/* Replaces the compared elements with the boolean result */
	AZO_TC_EQUAL,
	/* IDENTICAL */
	/* Allowed types - all, full azo_compare_identical semantics (implementation + value identity) */
	/* Replaces the compared elements with the boolean result */
	AZO_TC_IDENTICAL,
	/* COMPARE LT/LE/GT/GE TYPE(U8) */
	/* Allowed types - integers and reals (int8...double), both elements have to be of the given type */
	/* Direct primitive comparison, replaces the compared elements with the boolean result */
	/* NaN is unordered - no ordering operation with a NaN operand is true */
	AZO_TC_COMPARE_LT_TYPED,
	AZO_TC_COMPARE_LE_TYPED,
	AZO_TC_COMPARE_GT_TYPED,
	AZO_TC_COMPARE_GE_TYPED,
	/* COMPARE LT/LE/GT/GE */
	/* Allowed types - integers and reals, full azo_compare_binary semantics */
	/* (throws INVALID_TYPE on non-orderable operands; NaN is unordered) */
	/* Replaces the compared elements with the boolean result */
	AZO_TC_COMPARE_LT,
	AZO_TC_COMPARE_LE,
	AZO_TC_COMPARE_GT,
	AZO_TC_COMPARE_GE,

	/* Arithmetic and logic */

	/* Unary */
	/* boolean -> boolean */
	AZO_TC_LOGICAL_NOT,
	AZO_TC_NEGATE,
	AZO_TC_CONJUGATE,
	AZO_TC_BITWISE_NOT,

	/* Binary */
	/* boolean, boolean -> boolean */
	AZO_TC_LOGICAL_AND,
	AZO_TC_LOGICAL_OR,

	/* Allowed types Int32 ... Complex Double */
	/* OPERATION TYPE(U8) */
	AZO_TC_ADD_TYPED,
	AZO_TC_SUBTRACT_TYPED,
	AZO_TC_MULTIPLY_TYPED,
	AZO_TC_DIVIDE_TYPED,
	/* Allowed types Int32 ... Double */
	AZO_TC_MODULO_TYPED,
	/* OPERATION */
	AZO_TC_ADD,
	AZO_TC_SUBTRACT,
	AZO_TC_MULTIPLY,
	AZO_TC_DIVIDE,
	AZO_TC_MODULO,
	/* Increment/decrement in the value's own type (like ADD/SUBTRACT with the
	 * literal 1 followed by conversion back to the operand type) */
	AZO_TC_INCREMENT,
	AZO_TC_DECREMENT,
	/* Allowed types integers */
	AZO_TC_BITWISE_AND,
	AZO_TC_BITWISE_OR,
	AZO_TC_BITWISE_XOR,
	/* Allowed types integers; shift count is read as int32 */
	AZO_TC_SHIFT_LEFT,
	AZO_TC_SHIFT_RIGHT,

	/* Interface */
	/* GET_INTERFACE_IMMEDIATE TYPE(U32) */
	/* Replace the topmost element with its view of the interface (resolved */
	/* and autoboxed: the box holds the source lifecycle). Throw INVALID_TYPE */
	/* if the value cannot be viewed as the interface */
	AZO_TC_GET_INTERFACE_IMMEDIATE,

	/**
	 * @brief Invoke a function
	 * 
	 * [function, arg1, ..., argN]
	 * INVOKE U8:POS
	 * [result]
	 */
	AZO_TC_INVOKE,
	/**
	 * @brief Invoke a function with optional first parameter (this)
	 * 
	 * [function, this, arg1, ..., argN]
	 * INVOKE_MEMBER U8:POS
	 * [result]
	 * 
	 * The first argument is passed as the zeroeth argument to the function, which ignores it if its signature does not have this
	 */
	AZO_TC_INVOKE_MEMBER,
	/**
	 * @brief Return from frame
	 * 
	 * RETURN
	 * []
	 */
	AZO_TC_RETURN,
	/**
	 * @brief Return with value
	 * 
	 * RETURN_VALUE
	 * [value]
	 */
	AZO_TC_RETURN_VALUE,
	/**
	 * @brief Capture variables and create closure from compiled program
	 * 
	 * [program, val1, ...]
	 * CLOSURE N_VALUES(U32)
	 * [closure]
	 */
	AZO_TC_CLOSURE,

	/* Arrays */

	/* NEW_ARRAY */
	/* Create new array */
	/* Size of array is the topmost element of stack, replaced by array on completion */
	NEW_ARRAY,
	/* LOAD_ARRAY_ELEMENT */
	/* Array, index - index is popped from stack */
	LOAD_ARRAY_ELEMENT, /* LOAD_ARRAY_ELEMENT, RA, RB, RD */
	/* WRITE_ARRAY_ELEMENT */
	/* Array, index, value - the last two are popped from stack */
	WRITE_ARRAY_ELEMENT,

	/* Maps */
	/* NEW_MAP */
	/* Create new map (any/any, default hash/equal) */
	/* Size hint is the topmost element of stack, replaced by map on completion */
	NEW_MAP,
	/* LOAD_MAP_ELEMENT */
	/* Map, key - key is popped from stack, value pushed (null if absent) */
	LOAD_MAP_ELEMENT,
	/* WRITE_MAP_ELEMENT */
	/* Map, key, value - the last two are popped from stack */
	WRITE_MAP_ELEMENT,

	/* SET_MEMBER_PROPERTY */
	/* Instance, key, value - the value is a this-captured lambda whose signature
	 * is checked against the property signature; if the property is a member
	 * function (leading receiver argument) and the lambda matches the argument
	 * tail, the lambda's signature is rewritten and a skip-receiver flag set */
	SET_MEMBER_PROPERTY,

	/* Key */
	/* Instance, key -> value|null */
	AZO_TC_GET_PROPERTY,
	/**
	 * @brief Get function by name and argument types
	 * 
	 * GET_FUNCTION U8:N_ARGS
	 * [inst, name, arg1...]
	 * [inst, name, arg1..., func | null]
	 */
	AZO_TC_GET_FUNCTION,
	/**
	 * @brief Set property by name
	 * 
	 * SET_PROPERTY
	 * [instance, key, value]
	 * [boolean]
	 * 
	 * Throws NULL_DEREFERENCE if instance is null
	 * fixme: not implemented as of now: Throws INVALID_PROPERTY if there is no property with such name
	 */
	AZO_TC_SET_PROPERTY,
	/**
	 * @brief Get static function by name and argument types
	 * 
	 * GET_STATIC_FUNCTION U8:N_ARGS
	 * [class, name, arg1...]
	 * [class, name, arg1..., func | null]
	 * 
	 * Throws INVALID_TYPE if instance class is not a class
	 * Throws INVALID_TYPE if name is not a string
	 */
	AZO_TC_GET_STATIC_FUNCTION,
	/**
	 * @brief Get attribute by name
	 * 
	 * GET_ATTRIBUTE
	 * [instance, key]
	 * [value | null]
	 * 
	 * Throws INVALID_TYPE if instance is not a dictionary
	 */
	AZO_TC_GET_ATTRIBUTE,
	/**
	 * @brief Set value in dictionary
	 * 
	 * SET_ATTRIBUTE
	 * [instance, key, value]
	 * []
	 * 
	 * Throws INVALID_TYPE if instance is not a dictionary
	 * Throws INVALID_VALUE if the attribute cannot be set
	 */
	AZO_TC_SET_ATTRIBUTE,
	/**
	 * @brief Jump forward if shared datablock entry is set
	 * 
	 * JMP_IF_SHARED_SET I32:RADDR U32:POS
	 * Skips (static/shared) initializer if the entry is already initialized
	 */
	AZO_TC_JMP_IF_SHARED_SET,
	/**
	 * @brief Jump forward if static datablock entry is set
	 * 
	 * JMP_IF_CAPTURE_SET I32:RADDR U32:POS
	 * Skips (static/shared) initializer if the entry is already initialized
	 */
	AZO_TC_JMP_IF_CAPTURE_SET,
	/**
	 * @brief Verify the stack position against the compiler-tracked value
	 *
	 * DEBUG_CHECK_STACK U32:POS
	 * Throws if the stack length does not equal frame base + locals + POS
	 * (compiler sanity check, emitted at sentence/block boundaries)
	 */
	AZO_TC_DEBUG_CHECK_STACK,
	/**
	 * @brief Push the count of variadic extra arguments of the current frame
	 *
	 * VA_LEN
	 * [...] -> [..., count]
	 */
	AZO_TC_VA_LEN,
	/**
	 * @brief Push the idx-th variadic extra argument of the current frame
	 *
	 * [idx] -> [value]; throws OUT_OF_BOUNDS if idx is not below the extra count
	 */
	AZO_TC_VA_ELEMENT,
	/* Sets */
	/* NEW_SET */
	/* Create new set (any/any, default hash/equal) */
	/* Size hint is the topmost element of stack, replaced by set on completion */
	NEW_SET,
	/* WRITE_SET_ELEMENT */
	/* Set, value - the value is popped from stack */
	WRITE_SET_ELEMENT,

	/* Iterator for cycle support */
	/* GET_ITERATOR */
	/* Collection -> Collection, Iterator, Boolean (has elements) */
	AZO_TC_GET_ITERATOR,
	/* GET_ELEMENT */
	/* Collection, Iterator -> Collection, Iterator, Element */
	AZO_TC_GET_ITERATOR_ELEMENT,
	/* ITERATOR_NEXT */
	/* Collection, Iterator -> Collection, Iterator', Boolean (more) */
	AZO_TC_ITERATOR_NEXT,
	AZO_TC_END
};

/**
 * @brief Print one bytecode instruction
 * 
 * Unless d_len is 0, the terminating 0 is always written
 * 
 * @param d the destination buffer
 * @param d_len the size of destination buffer
 * @param ipc bytecode buffer
 * @param len the size of bytecode buffer
 * @return 
 */
unsigned int azo_bc_print_instruction(uint8_t *d, unsigned int d_len, const uint8_t *bc, unsigned int pos, unsigned int len);

unsigned int azo_bc_next_instruction(const uint8_t *bc, unsigned int pos, unsigned int len);

/* Debug */
typedef struct _AZOProgram AZOProgram;

#ifdef __cplusplus
}
#endif

#endif
