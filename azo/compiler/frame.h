#ifndef __AZO_COMPILER_FRAME_H__
#define __AZO_COMPILER_FRAME_H__

/*
 * A languge implementation based on AZ
 *
 * Copyright (C) Lauris Kaplinski 2021
 */

typedef struct _AZONode AZONode;

typedef struct _AZOFrame AZOFrame;

#include <az/packed-value.h>
#include <az/signature.h>

#include <azo/code.h>
#include <azo/compiler/scope.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief The compilation context
 * 
 * A container for independent bytecode object (program or function)
 * AZOFrame manages scopes and implements closure, const data and bytecode storage
 */
struct _AZOFrame {
	/**
	 * @brief Link to the parent frame (containing function)
	 * 
	 */
	AZOFrame *parent;
	/**
	 * @brief The signature of this code block (argument and return types)
	 *
	 * Interned and permanent; ret_type AZ_TYPE_NONE for void block.
	 */
	const AZFunctionSignature *signature;

	unsigned int this_is_captured;

	/* High-water mark of allocated variable positions - the total frame
	 * variable area (arguments + locals + hidden 'this' slots + reserved
	 * positions); sibling scopes reuse positions, so this is the maximum
	 * of simultaneously live variables, not their total count */
	unsigned int max_n_locals;

	/* Current scope */
	AZOScope *scope;
	/*
	 * Parent variables
	 *
	 * These are read-only references to variables from parent frames.
	 * During the compilation of function body these are reserved to program data values.
	 * The actual values are filled by binding during the execution of the code that defines the function.
	 */
	unsigned int n_captures;
	AZOVariableList *parent_vars;

	unsigned int n_static;
	unsigned int n_shared;

	/* Compiled bytecode */
	AZOCode code;
};

void azo_frame_init(AZOFrame *frame, AZOFrame *parent, unsigned int capture_this, const AZFunctionSignature *signature, unsigned int debug);
void azo_frame_finalize(AZOFrame *frame);
/**
 * @brief Create a new frame
 *
 * @param parent The parent frame (NULL for root)
 * @param capture_this Whether to capture the 'this' reference
 * @param signature The signature of this code block (interned, not owned)
 * @param debug Debug flag (non-zero to enable debugging)
 * @return Pointer to the newly created frame, or NULL on failure
 */
AZOFrame *azo_frame_new (AZOFrame *parent, unsigned int capture_this, const AZFunctionSignature *signature, unsigned int debug);
void azo_frame_delete (AZOFrame *frame);
void azo_frame_delete_tree (AZOFrame *frame);

void azo_frame_push_scope (AZOFrame *frame);
void azo_frame_pop_scope (AZOFrame *frame);

/**
 * @brief Reserve a stack position in the current scope without a variable
 * 
 * Advances the current scope's next-free position by one, so subsequently
 * declared variables get positions above the reserved slot. Used to keep the
 * resolver's variable positions in sync with compiler-emitted transient stack
 * values (e.g. a computation-mode block's saved flags).
 */
void azo_frame_reserve_pos (AZOFrame *frame);

AZOVariable *azo_frame_lookup_local_var (AZOFrame *frame, AZString *name);
AZOVariable *azo_frame_lookup_parent_var (AZOFrame *frame, AZString *name);
AZOVariable *azo_frame_lookup_chained (AZOFrame *frame, AZString *name);

unsigned int azo_frame_get_current_ip (AZOFrame *frame);
void azo_frame_update_JMP_to (AZOFrame *frame, unsigned int loc);

void azo_frame_reserve_data (AZOFrame *frame, unsigned int amount);
unsigned int azo_frame_append (AZOFrame *frame, const AZImplementation *impl, void *inst);
unsigned int azo_frame_append_value (AZOFrame *frame, const AZImplementation *impl, const AZValue *val);
unsigned int azo_frame_append_string (AZOFrame *frame, AZString *str);
unsigned int azo_frame_append_object (AZOFrame *frame, AZObject *obj);

/**
 * @brief Declare variable in current scope
 * 
 * @param frame The frame
 * @param name The variable name
 * @param type The type of variable
 * @return The variable object
 *
 */
AZOVariable *azo_frame_declare_variable (AZOFrame *frame, AZString *name, unsigned int type, unsigned int flags);
AZOVariable *azo_frame_declare_this(AZOFrame *frame, unsigned int type);
/**
 * @brief Ensure variable exists in current frame
 * 
 * Searches both local and parent variables for given name. If not found, recursively calls
 * azo_frame_ensure_variable in parent frame and if found, creates a parent variable in active
 * frame refering to it.
 * 
 * This is used to force variables from parent frames to be available in current frame for
 * binding to closures (compiled fonctions).
 * 
 * @param frame The frame
 * @param name The variable name
 * @return The existing or created variable object or NULL, is there is no such name in the chain.
 * 
 */
AZOVariable *azo_frame_ensure_variable (AZOFrame *frame, AZString *name);

#ifdef __cplusplus
}
#endif

#endif
