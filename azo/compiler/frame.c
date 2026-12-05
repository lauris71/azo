#define __AZO_COMPILER_FRAME_C__

/*
 * A languge implementation based on AZ
 *
 * Copyright (C) Lauris Kaplinski 2021
 */

#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include <az/object.h>
#include <az/packed-value.h>
#include <az/string.h>

#include <azo/compiler/frame.h>
#include <azo/keyword.h>
#include <azo/errors.h>

void
azo_frame_init(AZOFrame *frame, AZOFrame *parent, unsigned int capture_this, const AZFunctionSignature *signature, unsigned int debug)
{
	memset(frame, 0, sizeof(AZOFrame));
	frame->parent = parent;
	frame->signature = signature;

	frame->this_is_captured = capture_this;
	frame->n_captures = (capture_this) ? 1 : 0;
	// fixme: This goes to captures
	/* If this is present, reserve the first variable position to it */
	frame->scope = azo_scope_new (NULL, 0);
	azo_code_init(&frame->code, debug);
}

void
azo_frame_finalize(AZOFrame *frame)
{
	while (frame->scope) {
		azo_frame_pop_scope (frame);
	}
	azo_code_clear(&frame->code);
	azo_var_list_free(frame->parent_vars);
}

AZOFrame *
azo_frame_new (AZOFrame *parent, unsigned int capture_this, const AZFunctionSignature *signature, unsigned int debug)
{
	AZOFrame *frame = (AZOFrame *) calloc (1, sizeof (AZOFrame));
	azo_frame_init(frame, parent, capture_this, signature, debug);
	return frame;
}

void
azo_frame_delete (AZOFrame *frame)
{
	azo_frame_finalize(frame);
	free (frame);
}

void
azo_frame_delete_tree (AZOFrame *frame)
{
	if (frame->parent) azo_frame_delete_tree(frame->parent);
	azo_frame_delete (frame);
}

void
azo_frame_push_scope (AZOFrame *frame)
{
	frame->scope = azo_scope_new (frame->scope, frame->scope->next_var_pos);
}

void
azo_frame_pop_scope (AZOFrame *frame)
{
	AZOScope *scope = frame->scope;
	frame->scope = scope->parent;
	azo_scope_delete (scope);
}

/* Allocate the next variable position, tracking the high-water mark */

static unsigned int
frame_alloc_pos (AZOFrame *frame)
{
	unsigned int pos = frame->scope->next_var_pos++;
	if (frame->scope->next_var_pos > frame->max_n_locals) frame->max_n_locals = frame->scope->next_var_pos;
	return pos;
}

void
azo_frame_reserve_pos (AZOFrame *frame)
{
	frame_alloc_pos (frame);
}

AZOVariable *
azo_frame_lookup_local_var (AZOFrame *frame, AZString *name)
{
	return azo_scope_lookup_local_var_chained (frame->scope, name);
}

AZOVariable *
azo_frame_lookup_parent_var (AZOFrame *frame, AZString *name)
{
	AZOVariableList *list = azo_var_list_find(frame->parent_vars, name);
	return (list) ? &list->var : NULL;
}

AZOVariable *
azo_frame_lookup_chained (AZOFrame *frame, AZString *name)
{
	while (frame) {
		AZOVariable *var = azo_frame_lookup_local_var (frame, name);
		if (var) return var;
		var = azo_frame_lookup_parent_var (frame, name);
		if (var) return var;
		frame = frame->parent;
	}
	return NULL;
}

unsigned int
azo_frame_get_current_ip (AZOFrame *frame)
{
	return frame->code.bc_len;
}

void
azo_frame_update_JMP_to (AZOFrame *frame, unsigned int loc)
{
	int32_t raddr = (int) frame->code.bc_len - (int) (loc + 5);
	memcpy(frame->code.bc + loc + 1, &raddr, 4);
}

void
azo_frame_reserve_data (AZOFrame *frame, unsigned int amount)
{
	azo_code_reserve_data(&frame->code, amount);
}

#define noDEBUG_APPEND

unsigned int
azo_frame_append (AZOFrame *frame, const AZImplementation *impl, void *inst)
{
	unsigned int pos = frame->code.data_len;
	azo_code_write_instance(&frame->code, impl, inst);
	return frame->n_shared + pos;
}

unsigned int
azo_frame_append_value (AZOFrame *frame, const AZImplementation *impl, const AZValue *val)
{
	unsigned int pos = frame->code.data_len;
	const AZImplementation *content_impl;
	void *content_inst = az_value_get_inst(impl, val, &content_impl);
	azo_code_write_instance(&frame->code, content_impl, content_inst);
	return frame->n_shared + pos;
}

unsigned int
azo_frame_append_string (AZOFrame *frame, AZString *str)
{
	int pos = azo_code_find_block(&frame->code, (const AZImplementation *) &AZStringKlass, str);
	if (pos >= 0) return frame->n_shared + (unsigned int) pos;
	return frame->n_shared + azo_code_write_instance(&frame->code, (const AZImplementation *) &AZStringKlass, str);
}

unsigned int
azo_frame_append_object (AZOFrame *frame, AZObject *obj)
{
	int pos = azo_code_find_block(&frame->code, (const AZImplementation *) obj->klass, obj);
	if (pos >= 0) return frame->n_shared + (unsigned int) pos;
	return frame->n_shared + azo_code_write_instance(&frame->code, (const AZImplementation *) obj->klass, obj);
}

AZOVariable *
azo_frame_declare_variable (AZOFrame *frame, AZString *name, unsigned int type, unsigned int flags)
{
	if (azo_scope_lookup_local_var (frame->scope, name)) {
		fprintf(stderr, "Variable %s is already defined in current scope\n", name->str);
		return NULL;
	}
	unsigned int pos;
	if (flags & AZO_VARIABLE_FLAG_STATIC) {
		pos = frame->n_static++;
	} else if (flags & AZO_VARIABLE_FLAG_SHARED) {
		pos = frame->n_shared++;
	} else {
		pos = frame_alloc_pos (frame);
	}
	frame->scope->variables = azo_var_list_prepend(frame->scope->variables, name, pos);
	frame->scope->variables->var.flags = flags;
	frame->scope->variables->var.type = type;
	return &frame->scope->variables->var;
}

AZOVariable *
azo_frame_declare_this(AZOFrame *frame, unsigned int type)
{
	unsigned int pos = frame_alloc_pos (frame);
	frame->scope->variables = azo_var_list_prepend(frame->scope->variables, azo_keyword_str(AZO_KEYWORD_THIS), pos);
	frame->scope->variables->var.type = type;
	return &frame->scope->variables->var;
}

AZOVariable *
azo_frame_ensure_variable (AZOFrame *frame, AZString *name)
{
	AZOVariable *var = azo_frame_lookup_local_var (frame, name);
	if (var) return var;
	var = azo_frame_lookup_parent_var (frame, name);
	if (var) return var;
	if (frame->parent) {
		AZOVariable *prev = azo_frame_ensure_variable (frame->parent, name);
		if (!prev) return NULL;
		AZOVariableList *list = azo_var_list_prepend(frame->parent_vars, name, frame->n_captures++);
		list->var.parent = prev;
		frame->parent_vars = list;
		return &list->var;
	}
	return NULL;
}
