#ifndef __AZO_NODE_H__
#define __AZO_NODE_H__

/*
* A languge implementation based on AZ
*
* Copyright (C) Lauris Kaplinski 2016
*/

typedef struct _AZONode AZONode;
typedef struct _AZOTerm AZOTerm;

typedef struct _AZOFrame AZOFrame;

#include <stdio.h>

#include <az/packed-value.h>
#include <azo/calculate.h>
#include <azo/source.h>
#include <azo/tokenizer.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AZO_NODE_IS(e,t,st) (((e)->term.type == (t)) && ((e)->term.subtype == (st)))

/* Term types */
enum {
	/* Special */
	/**
	 * @brief Invalid term
	 * 
	 * Inserted into parse tree to allow continuing parsing after an error
	 */
	AZO_TERM_INVALID,
	/**
	 * @brief Empty or missing term
	 * 
	 * Marks an allowed missing value, e.g. missing 'else' block of if statement
	 */
	AZO_TERM_EMPTY,

	/**
	 * @brief Member block (postfix expression operator)
	 *
	 * The head is evaluated once, the block body is executed in its context
	 * (this == head value) and the whole node yields the head value.
	 * Exactly two children: the head expression and the body block.
	 *
	 * MEMBER_BLOCK
	 *   EXPRESSION
	 *   BLOCK
	 */
	AZO_TERM_MEMBER_BLOCK,

	/**
	 * @brief Full program
	 *
	 * PROGRAM
	 *   [SENTENCE ...]
	 */
	AZO_TERM_PROGRAM,
	/**
	 * @brief Block
	 *
	 * Groups sentences, creates a new scope
	 * Subtypes: BLOCK_PLAIN, BLOCK_DEFER. Block qualifiers (static context,
	 * computation mode) are carried in term.flags (AZO_TERM_FLAG_STATIC,
	 * AZO_TERM_FLAG_MODE_MASK) - flags are THE designator of block type.
	 *
	 * BLOCK
	 *   [SENTENCE ...]
	 */
	AZO_TERM_BLOCK,
	/**
	 * @brief Statement group
	 * 
	 * Groups statements (step or silent), does not create a new scope
	 *
	 * STATEMENT_GROUP
	 *   [STATEMENT ...]
	 */
	AZO_TERM_STATEMENT_GROUP,
	/**
	 * @brief Single keyword
	 * 
	 * return, break, continue, this, void, new, if, for, do
	 * 
	 */
	AZO_TERM_KEYWORD,
	/**
	 * @brief Declaration list
	 * 
	 * DECLARATION_LIST
	 *   EXPRESSION
	 *   DECLARATION, [DECLARATION ...]
	 */
	AZO_TERM_DECLARATION_LIST,
	/**
	 * @brief Variable declaration
	 * 
	 * DECLARATION
	 *   REFERENCE_VARIABLE
	 *   [EXPRESSION]
	 */
	AZO_TERM_DECLARATION,
	/**
	 * @brief Argument declaration
	 * 
	 * ARGUMENT_DECLARATION
	 *   EXPRESSION | EMPTY
	 *   REFERENCE_VARIABLE
	 */
	AZO_TERM_ARGUMENT_DECLARATION,
	/**
	 * @brief Catch clause
	 *
	 * CATCH
	 *   REFERENCE_VARIABLE (binding name)
	 *   LIST [REFERENCE ...] (filter exception/category names; empty = catch-all)
	 *   BLOCK (handler body)
	 */
	AZO_TERM_CATCH,
	/**
	 * @brief Function definition
	 * 
	 * FUNCTION - MEMBER
	 *   EXPRESSION | EMPTY
	 *   EXPRESSION
	 *   ARGUMENT_DECLARATION
	 *   SENTENCE
	 * FUNCTION - STATIC
	 *   EXPRESSION | EMPTY
	 *   ARGUMENT_DECLARATION
	 *   SENTENCE
	 */
	AZO_TERM_FUNCTION,
	/**
	 * @brief Function call
	 * 
	 * FUNCTION_CALL
	 *   EXPRESSION
	 *   LIST
	 */
	AZO_TERM_FUNCTION_CALL,
	/**
	 * @brief Array element
	 * 
	 * ARRAY_ELEMENT
	 *   EXPRESSION
	 *   EXPRESSION
	 */
	AZO_TERM_ARRAY_ELEMENT,
	/**
	 * @brief List of expressions
	 * 
	 * LIST
	 *   [EXPRESSION ...]
	 */
	AZO_TERM_LIST,
	/**
	 * @brief Variable reference
	 * 
	 * REFERENCE - VARIABLE/PROPERTY
	 *   val contains variable name
	 * REFERENCE - MEMBER
	 *   EXPRESSION
	 *   REFERENCE
	 * 
	 */
	AZO_TERM_REFERENCE,
	/**
	 * @brief Literal array
	 * 
	 * LITERAL_ARRAY
	 *   [EXPRESSION ...]
	 */
	AZO_TERM_LITERAL_ARRAY,
	/**
	 * @brief Map literal
	 *
	 * LITERAL_MAP
	 *   [EXPRESSION(key), EXPRESSION(value) ...]
	 */
	AZO_TERM_LITERAL_MAP,
	/**
	 * @brief Cast (either c-style or 'as')
	 * 
	 * CAST
	 *   EXPRESSION
	 *   EXPRESSION
	 */
	AZO_TERM_CAST,

	/* Operators */
	/**
	 * @brief Suffix ++ and --
	 * 
	 * SUFFIX
	 *   EXPRESSION
	 */
	AZO_TERM_SUFFIX,
	/**
	 * @brief Prefix operators
	 * 
	 * PREFIX
	 *   EXPRESSION
	 */
	AZO_TERM_PREFIX,
	AZO_TERM_BINARY,
	AZO_TERM_COMPARISON,
	AZO_TERM_ASSIGN,
	/* Type_operator */
	AZO_TERM_TEST,
	/* Selection (ternary) - CONDITION, TRUE_EXPRESSION, FALSE_EXPRESSION */
	AZO_TERM_SELECT,
	/* Computation-mode expression (finite/saturate/wrap) - MODE_EXPRESSION: EXPRESSION */
	AZO_TERM_MODE_EXPRESSION,

	/* Resolved expressions */
	/* Subtype is value type (or 0), value is set */
	AZO_TERM_CONSTANT,
	AZO_TERM_VARIABLE,
	/* Subtype is variable type */
	AZO_TERM_TYPE,
	/**
	 * @brief Generic type application (unresolved) - Head<Args...> or the array
	 * shorthand Type[] (sugar for array<Type>)
	 *
	 * TYPE_SIGNATURE
	 *   REFERENCE (head name path)
	 *   TYPE (type argument) ...
	 *
	 * Resolved by the resolver into a signature typecode (AZO_TERM_TYPE).
	 */
	AZO_TERM_TYPE_SIGNATURE,

	AZO_NUM_TERM_TYPES
};

/* Unspecified subtype */
#define AZO_TERM_GENERIC 0

/* Block subtypes (static context and computation modes are flags, not subtypes) */
enum {
	AZO_TERM_BLOCK_PLAIN,
	AZO_TERM_BLOCK_DEFER
};

/* Argument declaration subtypes (AZO_TERM_GENERIC is a plain argument) */
enum {
	/* Variadic argument (Type... NAME) - has to be the last argument, children: [type, name] */
	AZO_TERM_ARGUMENT_DECLARATION_VARARG = 1
};

/**
 * @brief Reference subtypes
 */
enum {
	/**
	 * @brief Single variable name
	 * 
	 */
	AZO_TERM_REFERENCE_VARIABLE,
	/**
	 * @brief Second component (after the dot) of member reference
	 * 
	 */
	AZO_TERM_REFERENCE_MEMBER,
	/**
	 * @brief Member object (dot operator)
	 *
	 * REFERENCE_PROPERTY
	 *   REFERENCE/ARRAY_ELEMENT/FUNCTION_CALL
	 *   REFERENCE_MEMBER
	 */
	AZO_TERM_REFERENCE_PROPERTY,
	/**
	 * @brief Attribute reference (arrow operator)
	 *
	 * REFERENCE_ATTRIBUTE
	 *   REFERENCE/ARRAY_ELEMENT/FUNCTION_CALL
	 *   REFERENCE_MEMBER (attribute name)
	 */
	AZO_TERM_REFERENCE_ATTRIBUTE,
	/**
	 * @brief Property or attribute reference
	 * 
	 * Created by resolver from barewords in object context where syntax cannot distinguish properties and attributes
	 * 
	 * REFERENCE_PROPERTY_OR_ATTRIBUTE
	 *   REFERENCE/ARRAY_ELEMENT/FUNCTION_CALL
	 *   REFERENCE_MEMBER (property or attribute name)
	 */
	AZO_TERM_REFERENCE_PROPERTY_OR_ATTRIBUTE
};

/**
 * @brief Function call subtypes
 * 
 * Resolves rearranges function call based on the expression type
 * 
 */
enum {
	/**
	 * @brief The expression is evaluated and then used as a function reference
	 * 
	 */
	AZO_TERM_FUNCTION_CALL_PLAIN,
	/**
	 * @brief Property lookup based first on arguments, then instance, arguments
	 * 
	 */
	AZO_TERM_FUNCTION_CALL_PROPERTY,
	/**
	 * @brief Attribute lookup based first on arguments, then instance, arguments
	 * 
	 */
	AZO_TERM_FUNCTION_CALL_ATTRIBUTE,
	/**
	 * @brief First property lookup, then attribute lookup
	 * 
	 */
	AZO_TERM_FUNCTION_CALL_PROPERTY_OR_ATTRIBUTE,
	/**
	 * @brief Static function call (class property without instance)
	 * 
	 */
	AZO_TERM_FUNCTION_CALL_STATIC
};

/* Variable subtypes */
enum {
	AZO_TERM_VARIABLE_LOCAL,
	AZO_TERM_VARIABLE_SHARED,
	AZO_TERM_VARIABLE_CAPTURE,
	AZO_TERM_VARIABLE_STATIC,
	/* The base of a variadic-slice element access (vals[i]): never a general value */
	AZO_TERM_VARIABLE_VARARG,
	/* A variadic-slice length read (vals.length): yields the extra count */
	AZO_TERM_VARIABLE_VARARG_LEN
};

/* Function subtypes */
enum {
	AZO_TERM_LAMBDA
};

/* Suffix subtypes */
enum {
	AZO_TERM_SUFFIX_INCREMENT,
	AZO_TERM_SUFFIX_DECREMENT
};

/* Prefix subtypes */
enum {
	AZO_TERM_PREFIX_INCREMENT,
	AZO_TERM_PREFIX_DECREMENT,
	AZO_TERM_PREFIX_PLUS,
	AZO_TERM_PREFIX_MINUS,
	AZO_TERM_PREFIX_NOT,
	AZO_TERM_PREFIX_TILDE
};

/* Arithmetic subtypes are defined in <azo/calculate.h> */

/* Comparison subtypes */
enum {
	AZO_TERM_COMPARISON_E,
	AZO_TERM_COMPARISON_NE,
	AZO_TERM_COMPARISON_LT,
	AZO_TERM_COMPARISON_LE,
	AZO_TERM_COMPARISON_GT,
	AZO_TERM_COMPARISON_GE,
	/* Identity (reference/value identity, no coercion) */
	AZO_TERM_COMPARISON_IDENTICAL,
	AZO_TERM_COMPARISON_NOT_IDENTICAL
};

/* Assign subtypes (priority 16) */
enum {
	AZO_TERM_ASSIGN_PLAIN,
	AZO_TERM_ASSIGN_PLUS,
	AZO_TERM_ASSIGN_MINUS,
	AZO_TERM_ASSIGN_STAR,
	AZO_TERM_ASSIGN_SLASH,
	AZO_TERM_ASSIGN_PERCENT,
	AZO_TERM_ASSIGN_SHIFT_LEFT,
	AZO_TERM_ASSIGN_SHIFT_RIGHT,
	AZO_TERM_ASSIGN_AND,
	AZO_TERM_ASSIGN_OR,
	AZO_TERM_ASSIGN_XOR
};

enum {
	AZO_TERM_TEST_IS,
	AZO_TERM_TEST_IMPLEMENTS
};

/* CAST subtypes */
enum {
	/* Primitive value conversion - (type) expression, flags EXACT/ROUNDED */
	AZO_TERM_CAST_CONVERT,
	/* Checked class/interface conversion - expression as Type */
	AZO_TERM_CAST_AS
};

struct _AZOTerm {
	/**
	 * @brief Term main type
	 *
	 */
	uint16_t type;
	/**
	 * @brief Term flags (AZO_TERM_FLAG_*)
	 *
	 */
	uint16_t flags;
	/**
	 * @brief Term subtype
	 *
	 */
	uint32_t subtype;

	/**
	 * @brief Term start in source code
	 *
	 */
	unsigned int start;
	/**
	 * @brief Term end in source code
	 *
	 */
	unsigned int end;
};

/* Term flags */
enum {
	/* Cast qualifier ((int16 exact) x - throw unless exact) */
	AZO_TERM_FLAG_EXACT = 1,
	/* Declaration qualifiers */
	AZO_TERM_FLAG_STATIC = 4,
	AZO_TERM_FLAG_SHARED = 8,
	AZO_TERM_FLAG_FINAL = 16,
	AZO_TERM_FLAG_WEAK = 32,
	AZO_TERM_FLAG_CONST = 64,
	/* Computation modes (finite/saturate/wrap) - one bit each; combinable in
	 * principle but currently mutually exclusive */
	AZO_TERM_FLAG_FINITE = 0x800,
	AZO_TERM_FLAG_SATURATE = 0x1000,
	AZO_TERM_FLAG_WRAP = 0x2000,
	/* Optimizer: this constant expression was found to throw at runtime and the
	 * warning was already emitted (suppresses duplicates across iterations) */
	AZO_TERM_FLAG_THROW_WARNED = 0x4000,
	AZO_TERM_DEBUG_RESOLVER_TREE = 0x100,
	AZO_TERM_DEBUG_OPTIMIZER_TREE = 0x200,
	AZO_TERM_DEBUG_INTERPRETER_STACK = 0x400,
};

/* The set of computation-mode flags */
#define AZO_TERM_FLAG_MODE_MASK (AZO_TERM_FLAG_FINITE | AZO_TERM_FLAG_SATURATE | AZO_TERM_FLAG_WRAP)

struct _AZONode {
	/* Tree implementation */
	AZONode *parent;
	AZONode *next;
	AZONode *children;

	AZOTerm term;

	/**
	 * @brief Value type (AZ_TYPE_*)
	 *
	 * AZ_TYPE_NONE for non-value nodes; the most precise inferred type for value nodes.
	 */
	unsigned int type;

	/* Need to align 16 bytes anyways */
	union {
		/* Function frame index (only for AZO_TERM_FUNCTION), index into AZOCompiler.frames */
		unsigned int frame_idx;
		/**
		 * @brief Variable index
		 * 
		 * AZO_TERM_VARIABLE
		 *   - position of the variable in the current frame stack (local) or datablock (parent, static, shared)
		 */
		unsigned int var_idx;
	};

	/* Optimizer */
	AZPackedValue value;
};

AZONode *azo_node_new(unsigned int type, unsigned int subtype, unsigned int start, unsigned int end);
/**
 * @brief Create a new node with children
 * 
 * Creates a new node and links the given children into its child list in
 * order. The next pointer of every child is written, so the list is always
 * properly terminated.
 * 
 * The last (tail) child may be NULL, in which case the list is terminated
 * at the previous child. Passing NULL for any child except the last is not
 * allowed (it would break the chain).
 * 
 * @param type term type of the new node
 * @param subtype term subtype of the new node
 * @param start term start in source code
 * @param end term end in source code
 * @param n_children number of child arguments
 * @param ... the children, in order
 * @return the new node
 */
AZONode *azo_node_new_with_children(unsigned int type, unsigned int subtype, unsigned int start, unsigned int end, unsigned int n_children, ...);

void azo_node_free (AZONode *expr);
void azo_node_free_tree (AZONode *expr);
/* Free a chain of nodes linked by the next pointer (each node's own subtree included) */
void azo_node_free_chain (AZONode *expr);
void azo_node_clear_children (AZONode *expr);
AZONode *azo_node_duplicate_tree(AZONode *node);

/**
 * @brief Flatten a node tree into an array
 * 
 * Writes the nodes of the tree into the given array in pre-order (node first,
 * then children recursively, then next sibling). The array contains pointers
 * to the original nodes, so attached values (e.g. constants) are preserved.
 * 
 * At most max_nodes nodes are written. The return value is the total number
 * of nodes in the tree, so if it exceeds max_nodes the array was truncated.
 * 
 * @param node the root node (its siblings are flattened too)
 * @param nodes output array
 * @param max_nodes capacity of the output array
 * @return the total number of nodes
 */
unsigned int azo_node_flatten (AZONode *node, AZONode **nodes, unsigned int max_nodes);

AZONode *azo_node_new_number (const AZOSource *src, const AZOToken *token);
AZONode *azo_node_new_integer (const AZOSource *src, const AZOToken *token);
AZONode *azo_node_new_floating_point (const AZOSource *src, const AZOToken *token);
AZONode *azo_node_new_text (const AZOSource *src, const AZOToken *token);
AZONode *azo_node_new_reference (unsigned int subtype, const AZOSource *src, const AZOToken *token);

/**
 * @brief Get prefix term subtype from token
 * 
 * @param token the token to check
 * @return the subtype, or -1 if not a prefix operator
 */
int azo_token_get_prefix_term(const AZOToken *token);

/**
 * @brief Get assignment term subtype from token
 * 
 * @param token the token to check
 * @return the subtype, or -1 if not an assignment operator
 */
int azo_token_get_assignment_term(const AZOToken *token);

/**
 * @brief Get comparison term subtype from token
 * 
 * @param token the token to check
 * @return the subtype, or -1 if not a comparison operator
 */
int azo_token_get_comparison_term(const AZOToken *token);

/**
 * @brief Get binary (arithmetic/logical/bitwise) term subtype from token
 * 
 * @param token the token to check
 * @return the subtype, or -1 if not a binary operator
 */
int azo_token_get_binary_term(const AZOToken *token);

void azo_node_print (AZONode *expr, FILE *ofs);
void azo_node_print_list (AZONode *expr, FILE *ofs, const char *separator);

void azo_node_print_info(AZONode *expr, FILE *ofs, AZOSource *src, unsigned int indent);

#ifdef __cplusplus
}
#endif

#endif
