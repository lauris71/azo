#define __AZO_PARSER_C__

/*
* A languge implementation based on AZ
*
* Copyright (C) Lauris Kaplinski 2016
*/

#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include <arikkei/arikkei-utils.h>

#include <az/string.h>
#include <az/extend.h>
#include <az/classes/value-array.h>
#include <az/collections/map.h>

#include <azo/errors.h>
#include <azo/keyword.h>
#include <azo/operator.h>
#include <azo/parser.h>

static unsigned int parse_program (AZOParser *parser, AZOToken *token);
static unsigned int parse_sentences (AZOParser *parser, AZOToken *token);
static unsigned int parse_sentence (AZOParser *parser, AZOToken *token);
static unsigned int parse_block (AZOParser *parser, AZOToken *token, unsigned int subtype, unsigned int flags);
static unsigned int parse_member_block (AZOParser *parser, AZOToken *token, unsigned int left_precedence);
static unsigned int parse_line (AZOParser *parser, AZOToken *token, int quals, AZONode *expr);
static unsigned int parse_statement (AZOParser *parser, AZOToken *token, int quals, AZONode *expr);
static unsigned int parse_step_statement (AZOParser *parser, AZOToken *token, int quals, AZONode *expr);
#ifdef HAS_DEBUG_KEYWORD
static int parse_debug(AZOParser *parser, AZOToken *token);
#endif

static unsigned int azo_parser_parse_return (AZOParser *parser, AZOToken *token);
static unsigned int azo_parser_parse_declaration (AZOParser *parser, AZOToken *token, int quals);
static unsigned int azo_parser_parse_single_declaration (AZOParser *parser, AZOToken *token);
static unsigned int azo_parser_parse_silent_statement (AZOParser *parser, AZOToken *token);
static unsigned int azo_parser_parse_expression (AZOParser *parser, AZOToken *token, unsigned int left_precedence);
static unsigned int azo_parser_parse_parenthesized_expression (AZOParser *parser, AZOToken *token, unsigned int is_static, unsigned int left_precedence);
static unsigned int azo_parser_parse_naked_expression (AZOParser *parser, AZOToken *token, unsigned int left_precedence);
static unsigned int azo_parser_continue_expression (AZOParser *parser, AZOToken *token, unsigned int left_precedence);
static unsigned int azo_parser_parse_prefix_expression (AZOParser *parser, AZOToken *token);
static unsigned int parse_assignment_statement (AZOParser *parser, AZOToken *token);

static void parser_report_error (AZOParser *parser, const AZOToken *token, unsigned int errval);

static unsigned int azo_parser_type = 0;
static AZOParserClass *azo_parser_class = NULL;

unsigned int
azo_parser_get_type (void)
{
	if (!azo_parser_type) {
		azo_parser_class = (AZOParserClass *) az_register_type (&azo_parser_type, (const unsigned char *) "AZOParser", AZ_TYPE_BLOCK, sizeof (AZOParserClass), sizeof (AZOParser), AZ_FLAG_ZERO_MEMORY, 0, 0,
		NULL, NULL, NULL);
	}
	return azo_parser_type;
}

void
azo_parser_setup (AZOParser *parser, AZOSource *src)
{
	parser->src = src;
	azo_source_ref(src);
	azo_tokenizer_setup (&parser->tokenizer, src->cdata, src->csize);
	parser->current = NULL;
	parser->n_errors = 0;
}

void
azo_parser_release (AZOParser *parser)
{
	azo_tokenizer_release (&parser->tokenizer);
	azo_source_unref(parser->src);
}

AZONode *
azo_parser_parse (AZOParser *parser)
{
	AZOToken token = {0};
	unsigned int result;

	if (azo_tokenizer_get_next_token (&parser->tokenizer, &token)) {
		result = parse_program (parser, &token);
		/* Report at top level only if the error was not logged during recovery */
		if (result && !parser->n_errors) {
			parser_report_error (parser, &token, result);
		}
		if (azo_tokenizer_has_next_token(&parser->tokenizer, &token)) {
			/* Either parsing error or unexpected end of block */
		}
	}

	return parser->current;
}

/*
 * Skip garbage after a syntax error until a trustworthy anchor:
 * ';' (consumed), '}' (kept) or EOF
 * Braces are balanced so a garbage block/literal does not eat the
 * closing brace of the enclosing block.
 * ';' anchors at any depth because it cannot legally appear inside
 * parentheses/brackets (the for header is the only exception and
 * re-synchronizing there is still better than eating the block end)
 */

static void
parser_synchronize (AZOParser *parser, AZOToken *token)
{
	unsigned int brace_depth = 0;
	while (token->type != AZO_TOKEN_EOF) {
		if (!brace_depth) {
			if (token->type == AZO_TOKEN_SEMICOLON) {
				/* Consume and stop */
				azo_tokenizer_get_next_token (&parser->tokenizer, token);
				return;
			}
			if (token->type == AZO_TOKEN_RIGHT_BRACE) {
				/* Keep and stop */
				return;
			}
		}
		if (token->type == AZO_TOKEN_LEFT_BRACE) {
			brace_depth += 1;
		} else if (token->type == AZO_TOKEN_RIGHT_BRACE) {
			brace_depth -= 1;
		}
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return;
	}
}

static void
parser_report_error (AZOParser *parser, const AZOToken *token, unsigned int errval)
{
	/* Log the error into the parser error list */
	if (parser->n_errors < AZO_PARSER_MAX_ERRORS) {
		AZOParserError *error = &parser->errors[parser->n_errors++];
		error->code = errval;
		error->token = *token;
		strncpy(error->message, azo_get_error_str(errval), sizeof (error->message) - 1);
		error->message[sizeof (error->message) - 1] = 0;
	}
	fprintf(stderr, "%s\n", (parser->src->name) ? (const char *) parser->src->name->str : "unnamed script");
	fprintf (stderr, "%s at line ", azo_get_error_str(errval));
	if (!azo_tokenizer_is_eof (&parser->tokenizer, token)) {
		unsigned int first, last;
		if (azo_source_find_line_range (parser->src, token->start, token->end, &first, &last)) {
			fprintf (stderr, "%d near ", first + 1);
			azo_source_print_token (parser->src, token->start, token->end, stderr);
			fprintf (stderr, "\n");
			/* fixme: Keep track of the last processed token */
			azo_source_print_lines (parser->src, first, last + 1, stderr);
		}
	} else {
		fprintf (stderr, "near EOF\n");
		azo_source_ensure_lines(parser->src);
		azo_source_print_lines (parser->src, parser->src->n_lines - 1, parser->src->n_lines, stderr);
	}
}

AZONode *
parser_peek_last (AZOParser *parser)
{
	AZONode *last;
	arikkei_return_val_if_fail (parser->current != NULL, NULL);
	arikkei_return_val_if_fail (parser->current->children != NULL, NULL);
	last = parser->current->children;
	while (last->next) last = last->next;
	return last;
}

/* Append expression to the rightmost position at the current level */

static void
parser_append (AZOParser *parser, AZONode *expr)
{
	expr->parent = parser->current;
	if (!parser->current->children) {
		parser->current->children = expr;
	} else {
		AZONode *last;
		last = parser_peek_last (parser);
		last->next = expr;
	}
}

/* Detach and return the rightmost expression at the current level */
AZONode *
parser_detach_last (AZOParser *parser)
{
	AZONode *prev, *last;
	arikkei_return_val_if_fail (parser->current != NULL, NULL);
	arikkei_return_val_if_fail (parser->current->children != NULL, NULL);
	prev = NULL;
	last = parser->current->children;
	while (last->next) {
		prev = last;
		last = last->next;
	}
	if (prev) {
		prev->next = NULL;
	} else {
		parser->current->children = NULL;
	}
	return last;
}

/* Append expression and push it as the new parent */

static void
parser_push (AZOParser *parser, AZONode *expr)
{
	parser_append (parser, expr);
	parser->current = expr;
}

/* Pop current and go to previous parent */

static void
parser_pop (AZOParser *parser)
{
	arikkei_return_if_fail (parser->current->parent != NULL);
	parser->current = parser->current->parent;
}

static unsigned int
term_is_silent_statement (AZOTerm *expr)
{
	if (expr->type == AZO_TERM_EMPTY) return 1;
	if (expr->type == AZO_TERM_ASSIGN) return 1;
	if (expr->type == AZO_TERM_FUNCTION_CALL) return 1;
	if (expr->type == AZO_TERM_MEMBER_BLOCK) return 1;
	if (expr->type == AZO_TERM_PREFIX) {
		if (expr->subtype == AZO_TERM_PREFIX_INCREMENT) return 1;
		if (expr->subtype == AZO_TERM_PREFIX_DECREMENT) return 1;
	} else if (expr->type == AZO_TERM_SUFFIX) {
		if (expr->subtype == AZO_TERM_SUFFIX_INCREMENT) return 1;
		if (expr->subtype == AZO_TERM_SUFFIX_DECREMENT) return 1;
	}
	return 0;
}

/* Whether the term is a nonempty silent statement (can be an item of Silent_multi_statement) */

static unsigned int
term_is_nonempty_silent_statement (AZOTerm *term)
{
	if (term->type == AZO_TERM_ASSIGN) return 1;
	if (term->type == AZO_TERM_FUNCTION_CALL) return 1;
	if (term->type == AZO_TERM_PREFIX) {
		if (term->subtype == AZO_TERM_PREFIX_INCREMENT) return 1;
		if (term->subtype == AZO_TERM_PREFIX_DECREMENT) return 1;
	} else if (term->type == AZO_TERM_SUFFIX) {
		if (term->subtype == AZO_TERM_SUFFIX_INCREMENT) return 1;
		if (term->subtype == AZO_TERM_SUFFIX_DECREMENT) return 1;
	}
	return 0;
}

/* Whether the term is a nonempty step statement (can be an item of Multi_statement) */

static unsigned int
term_is_nonempty_step_statement (AZOTerm *term)
{
	if (term->type == AZO_TERM_DECLARATION_LIST) return 1;
	return term_is_nonempty_silent_statement(term);
}

/* Create a reference node with an explicit name (for multi-word type names) */

static AZONode *
new_named_reference (unsigned int subtype, unsigned int start, unsigned int end, const char *name)
{
	AZONode *expr = azo_node_new (AZO_TERM_REFERENCE, subtype, start, end);
	AZString *str = az_string_new ((const uint8_t *) name);
	az_packed_value_transfer_string (&expr->value, str);
	return expr;
}

/*
 * Whether the node is a valid type expression: a NAME[.NAME...] path
 * (AZO_TERM_REFERENCE_VARIABLE, or a chain of AZO_TERM_REFERENCE_PROPERTY whose
 * links are all variable references). Type expressions must be resolvable to a
 * class at compile time through globals/global namespaces (link time), so
 * general expressions (array references, calls, casts, ...) are not allowed
 * (language.txt: Type_expression)
 */

static unsigned int
node_is_name_path (const AZONode *node)
{
	if (node->term.type != AZO_TERM_REFERENCE) return 0;
	if (node->term.subtype == AZO_TERM_REFERENCE_VARIABLE) return 1;
	if (node->term.subtype != AZO_TERM_REFERENCE_PROPERTY) return 0;
	if (!node->children || !node->children->next || node->children->next->next) return 0;
	if (!node_is_name_path (node->children)) return 0;
	return node->children->next->term.type == AZO_TERM_REFERENCE &&
		node->children->next->term.subtype == AZO_TERM_REFERENCE_MEMBER;
}

/* Whether the node is a valid type expression: a name path or a generic type
 * application (Head<Args...> / the array shorthand), both produced by
 * parse_type_expression (language.txt: Type_expression) */
static unsigned int
node_is_type_expression (const AZONode *node)
{
	return node_is_name_path (node) || (node->term.type == AZO_TERM_TYPE_SIGNATURE);
}

/* Whether the token can start an expression (used to disambiguate primitive casts from parenthesized class values) */

static unsigned int
token_can_start_expression (AZOParser *parser, const AZOToken *token)
{
	if (AZO_TOKEN_IS_WORD (token)) return 1;
	if (AZO_TOKEN_IS_NUMBER (token)) return 1;
	if (token->type == AZO_TOKEN_TEXT) return 1;
	if (token->type == AZO_TOKEN_LEFT_PARENTHESIS) return 1;
	if (token->type == AZO_TOKEN_LEFT_BRACE) return 1;
	/* Prefix operators */
	if (AZO_TOKEN_IS_OPERATOR (token)) return azo_token_get_prefix_term (token) >= 0;
	return 0;
}

static unsigned int parse_operator (AZOParser *parser, AZOToken *token);
static unsigned int parse_type_operator (AZOParser *parser, AZOToken *token);
static unsigned int parse_for (AZOParser *parser, AZOToken *token);
static unsigned int parse_while (AZOParser *parser, AZOToken *token);
static unsigned int parse_do (AZOParser *parser, AZOToken *token);
static unsigned int parse_if (AZOParser *parser, AZOToken *token);
static unsigned int parse_try (AZOParser *parser, AZOToken *token);
static unsigned int parse_catch_clause (AZOParser *parser, AZOToken *token);
static unsigned int parse_throw (AZOParser *parser, AZOToken *token);
static unsigned int parse_exception_declaration (AZOParser *parser, AZOToken *token);
static unsigned int parse_function_call (AZOParser *parser, AZOToken *token);
static unsigned int parse_new (AZOParser *parser, AZOToken *token);
static unsigned int parse_array_literal (AZOParser *parser, AZOToken *token);
static unsigned int parse_array_element (AZOParser *parser, AZOToken *token);
static unsigned int parse_type_expression (AZOParser *parser, AZOToken *token);
static unsigned int lookahead_type_then_name (AZOParser *parser, AZOToken *token);
static unsigned int parse_multi_statement (AZOParser *parser, AZOToken *token, unsigned int terminator, unsigned int silent_only);
static unsigned int parse_argument_definition (AZOParser *parser, AZOToken *token, unsigned int *has_type);
static unsigned int continue_arguments_definition (AZOParser *parser, AZOToken *token, unsigned int *any_typed, unsigned int *any_untyped);
static unsigned int parse_lambda (AZOParser *parser, AZOToken *token, unsigned int left_precedence, unsigned int start, unsigned int type_allowed, unsigned int is_static);
static unsigned int parse_mode_expression (AZOParser *parser, AZOToken *token, unsigned int mode_flag, unsigned int left_precedence);
static int parse_keyword(AZOParser *parser, AZOToken *token, unsigned int keyword);
static int parse_qualifiers(AZOParser *parser, AZOToken *token, int *quals);

/*
 * Program:
 *   Sentences
 */

static unsigned int
parse_program (AZOParser *parser, AZOToken *token)
{
	AZONode *node = azo_node_new (AZO_TERM_PROGRAM, AZO_TERM_GENERIC, token->start, token->end);
	parser->current = node;
	unsigned int result = parse_sentences (parser, token);
	node->term.end = token->start;
	if (result) return result;
	if (token->type != AZO_TOKEN_EOF) {
		return AZO_PARSER_ERROR_SYNTAX;
	}
	if (parser->current != node) {
		fprintf(stderr, "parse_program: Internal error\n");
	}
	return result;
}

/*
 * Sentences:
 *   [Sentence ...]
 */

static unsigned int
parse_sentences (AZOParser *parser, AZOToken *token)
{
	unsigned int result = AZO_ERROR_NONE;
	/* Sentence list is terminated either by EOF or closing BRACE */
	while ((token->type != AZO_TOKEN_EOF) && (token->type != AZO_TOKEN_RIGHT_BRACE)) {
		unsigned int n_errors_before, lresult;
		if (parser->n_errors >= AZO_PARSER_MAX_ERRORS) {
			/* Too many errors - abort parsing */
			parser_report_error (parser, token, AZO_PARSER_ERROR_TOO_MANY_ERRORS);
			if (!result) result = AZO_PARSER_ERROR_TOO_MANY_ERRORS;
			break;
		}
		n_errors_before = parser->n_errors;
		lresult = parse_sentence(parser, token);
		if (lresult) {
			if (parser->n_errors == n_errors_before) {
				/* Error was not handled inside - report and recover at this level */
				unsigned int err_start = token->start;
				AZONode *poison;
				parser_report_error (parser, token, lresult);
				parser_synchronize (parser, token);
				poison = azo_node_new (AZO_TERM_INVALID, AZO_TERM_GENERIC, err_start, token->start);
				parser_append (parser, poison);
			}
			/* Keep parsing the remaining sentences but return the first error */
			if (!result) result = lresult;
		}
	}
	return result;
}

/*
 * Sentence:
 *   1. for
 *   2. while
 *   3. do
 *   4. if
 *   5. Block
 *   5.1.  { Sentences }
 *   5.2.  static/defer/finite/wrap/saturate { Sentences }
 *   5.3.  Expression { Sentences }
 *   6. Line
 *   6.1.  Statement ;
 *   6.2.1.    EMPTY ;
 * 	 6.2.2.    return ;
 * 	 6.2.3.    break ;
 * 	 6.2.4.    continue ;
 *   6.2.5.    Step_statement ;
 *   7.  Multi_statement ;
 */

static unsigned int
parse_sentence (AZOParser *parser, AZOToken *token)
{
	/* for, while, do, if */
	if (azo_token_is_keyword (token, AZO_KEYWORD_FOR, parser->src)) {
		return parse_for (parser, token);
	} else if (azo_token_is_keyword (token, AZO_KEYWORD_WHILE, parser->src)) {
		return parse_while (parser, token);
	} else if (azo_token_is_keyword (token, AZO_KEYWORD_DO, parser->src)) {
		return parse_do (parser, token);
	} else if (azo_token_is_keyword (token, AZO_KEYWORD_IF, parser->src)) {
		return parse_if (parser, token);
	} else if (azo_token_is_keyword (token, AZO_KEYWORD_TRY, parser->src)) {
		return parse_try (parser, token);
	}
	/* EMPTY, return, break, continue, throw, exception */
	/* These go through parse_line to capture ';' */
	if (token->type == AZO_TOKEN_SEMICOLON) {
		return parse_line(parser, token, 0, NULL);
	} else if (azo_token_is_keyword(token, AZO_KEYWORD_RETURN, parser->src)) {
		return parse_line(parser, token, 0, NULL);
	} else if (azo_token_is_keyword(token, AZO_KEYWORD_BREAK, parser->src)) {
		return parse_line(parser, token, 0, NULL);
	} else if (azo_token_is_keyword(token, AZO_KEYWORD_CONTINUE, parser->src)) {
		return parse_line(parser, token, 0, NULL);
	} else if (azo_token_is_keyword(token, AZO_KEYWORD_THROW, parser->src)) {
		return parse_line(parser, token, 0, NULL);
	} else if (azo_token_is_keyword(token, AZO_KEYWORD_EXCEPTION, parser->src)) {
		return parse_line(parser, token, 0, NULL);
#ifdef HAS_DEBUG_KEYWORD
	} else if (azo_token_is_keyword(token, AZO_KEYWORD_DEBUG, parser->src)) {
		return parse_line(parser, token, 0, NULL);
#endif
	}
	/* Block, Step_statement */
	/* Defer block (takes no qualifiers) */
	if (azo_token_is_keyword (token, AZO_KEYWORD_DEFER, parser->src)) {
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		if (token->type != AZO_TOKEN_LEFT_BRACE) return AZO_PARSER_ERROR_SYNTAX;
		return parse_block (parser, token, AZO_TERM_BLOCK_DEFER, 0);
	}
	/* First start with qualifiers because these may go to both block and line */
	int quals = 0;
	unsigned int result = parse_qualifiers(parser, token, &quals);
	if (result) return result;
	if (token->type == AZO_TOKEN_EOF) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	if (token->type == AZO_TOKEN_LEFT_BRACE) {
		/* Qualified block: only static and computation modes are allowed */
		if (quals & ~(AZO_TERM_FLAG_STATIC | AZO_TERM_FLAG_MODE_MASK)) return AZO_PARSER_ERROR_SYNTAX;
		return parse_block (parser, token, AZO_TERM_BLOCK_PLAIN, quals);
	}
	/* Member_block is a postfix expression operator ({ in continue_expression) */
	/* All keywords are processed so fetch an expression */
	/* Either Declaration or Silent Statement - both start with expression */
	/* A generic type application (map<...> x) must not be parsed as a comparison */
	if (lookahead_type_then_name (parser, token)) {
		result = parse_type_expression (parser, token);
	} else {
		result = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_COMMA);
	}
	if (result) return result;
	AZONode *expr = parser_detach_last(parser);
	/* Line */
	return parse_line (parser, token, quals, expr);
}

/*
 * Block:
 *   { Sentences }
 *
 * Subtype is AZO_TERM_BLOCK_PLAIN or AZO_TERM_BLOCK_DEFER; block qualifiers
 * (static, computation modes) are in term.flags. Token is at opening brace.
 */

static unsigned int
parse_block (AZOParser *parser, AZOToken *token, unsigned int subtype, unsigned int flags)
{
	/* Block */
	unsigned int start = token->start;
	unsigned int end = token->end;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	AZONode *blk = azo_node_new (AZO_TERM_BLOCK, subtype, start, end);
	blk->term.flags = flags;
	parser_push (parser, blk);
	int result = parse_sentences (parser, token);
	blk->term.end = token->end;
	parser_pop (parser);
	/* Block has to end with "}" (kept by synchronize after inner errors) */
	if (token->type == AZO_TOKEN_EOF) {
		return (result) ? result : AZO_PARSER_ERROR_UNEXPECTED_EOF;
	}
	if (token->type != AZO_TOKEN_RIGHT_BRACE) {
		return (result) ? result : AZO_PARSER_ERROR_END_OF_BLOCK_MISSING;
	}
	azo_tokenizer_get_next_token (&parser->tokenizer, token);
	return result;
}

/*
 * Member_block (postfix operator):
 *   Expression { Sentences }
 *
 * The head expression is the last parsed node, token is at opening brace
 * MEMBER_BLOCK
 *   head
 *   BLOCK
 */

static unsigned int
parse_member_block (AZOParser *parser, AZOToken *token, unsigned int left_precedence)
{
	AZONode *head = parser_detach_last (parser);
	unsigned int start = head->term.start;
	int result = parse_block (parser, token, AZO_TERM_BLOCK_PLAIN, 0);
	if (result) {
		azo_node_free_tree (head);
		return result;
	}
	AZONode *blk = parser_detach_last (parser);
	AZONode *mb = azo_node_new_with_children (AZO_TERM_MEMBER_BLOCK, AZO_TERM_GENERIC, start, blk->term.end, 2, head, blk);
	parser_append (parser, mb);
	return azo_parser_continue_expression (parser, token, left_precedence);
}

/* Move the last statement under a new statement group node and push the group as the current node */

static void
parser_wrap_last_in_statement_group (AZOParser *parser)
{
	AZONode *last = parser_detach_last (parser);
	AZONode *group = azo_node_new (AZO_TERM_STATEMENT_GROUP, AZO_TERM_GENERIC, last->term.start, last->term.end);
	parser_push (parser, group);
	parser_append (parser, last);
}

/*
 * Parse the remaining items of a multi statement (token is at the first comma)
 * Items are appended to the current node (a statement group)
 */

static unsigned int
parse_remaining_multi_statement (AZOParser *parser, AZOToken *token, unsigned int silent_only)
{
	while (token->type == AZO_TOKEN_COMMA) {
		AZONode *last = parser_peek_last (parser);
		unsigned int result;
		/* Only nonempty statements of the appropriate kind can be comma-separated */
		if (!last || !(silent_only ? term_is_nonempty_silent_statement (&last->term) : term_is_nonempty_step_statement (&last->term))) return AZO_PARSER_ERROR_SYNTAX;
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		/* Items cannot be empty */
		if ((token->type == AZO_TOKEN_COMMA) || (token->type == AZO_TOKEN_SEMICOLON) || (token->type == AZO_TOKEN_RIGHT_PARENTHESIS)) return AZO_PARSER_ERROR_SYNTAX;
		if (silent_only) {
			result = azo_parser_parse_silent_statement (parser, token);
		} else {
			result = parse_step_statement (parser, token, -1, NULL);
		}
		if (result) return result;
	}
	return AZO_ERROR_NONE;
}

/*
 * Multi_statement / Silent_multi_statement:
 *   Nonempty_statement [, Nonempty_statement ...]
 *
 * Parses comma-separated statements into the current node
 * If more than one statement is present they are collected under a STATEMENT_GROUP node
 * After completion token points at the expected terminator (';' or ')'), which is not consumed
 */

static unsigned int
parse_multi_statement (AZOParser *parser, AZOToken *token, unsigned int terminator, unsigned int silent_only)
{
	unsigned int result;
	if (silent_only) {
		result = azo_parser_parse_silent_statement (parser, token);
	} else {
		result = parse_step_statement (parser, token, -1, NULL);
	}
	if (result) return result;
	if (token->type == AZO_TOKEN_COMMA) {
		AZONode *group;
		parser_wrap_last_in_statement_group (parser);
		group = parser->current;
		result = parse_remaining_multi_statement (parser, token, silent_only);
		if (!result) group->term.end = parser_peek_last (parser)->term.end;
		parser_pop (parser);
		if (result) return result;
	}
	if (token->type != terminator) {
		return (terminator == AZO_TOKEN_SEMICOLON) ? AZO_PARSER_ERROR_SEMICOLON_MISSING : AZO_PARSER_ERROR_CLOSING_PARENTHESIS_MISSING;
	}
	return AZO_ERROR_NONE;
}

/*
 * Line:
 *   Statement ;
 *   Multi_statement ;
 */

/* Whether the token clearly starts a new sentence or ends the block
 * (used for missing semicolon repair) */

static unsigned int
token_is_sentence_boundary (AZOParser *parser, const AZOToken *token)
{
	if ((token->type == AZO_TOKEN_EOF) || (token->type == AZO_TOKEN_RIGHT_BRACE) || (token->type == AZO_TOKEN_LEFT_BRACE)) return 1;
	if (azo_token_is_keyword (token, AZO_KEYWORD_FOR, parser->src)) return 1;
	if (azo_token_is_keyword (token, AZO_KEYWORD_WHILE, parser->src)) return 1;
	if (azo_token_is_keyword (token, AZO_KEYWORD_DO, parser->src)) return 1;
	if (azo_token_is_keyword (token, AZO_KEYWORD_IF, parser->src)) return 1;
	if (azo_token_is_keyword (token, AZO_KEYWORD_ELSE, parser->src)) return 1;
	if (azo_token_is_keyword (token, AZO_KEYWORD_RETURN, parser->src)) return 1;
	if (azo_token_is_keyword (token, AZO_KEYWORD_BREAK, parser->src)) return 1;
	if (azo_token_is_keyword (token, AZO_KEYWORD_CONTINUE, parser->src)) return 1;
	if (azo_token_is_keyword (token, AZO_KEYWORD_DEBUG, parser->src)) return 1;
	if (azo_token_is_keyword (token, AZO_KEYWORD_STATIC, parser->src)) return 1;
	if (azo_token_is_keyword (token, AZO_KEYWORD_SHARED, parser->src)) return 1;
	if (azo_token_is_keyword (token, AZO_KEYWORD_CONST, parser->src)) return 1;
	if (azo_token_is_keyword (token, AZO_KEYWORD_WEAK, parser->src)) return 1;
	if (azo_token_is_keyword (token, AZO_KEYWORD_FINAL, parser->src)) return 1;
	return 0;
}

/*
 * Line
 *   Statement ;
 *   Multi_Statement ;
 * 
 * Both qualifiers and expression may already be parsed by previous step
 */

 static unsigned int
parse_line(AZOParser *parser, AZOToken *token, int quals, AZONode *expr)
{
	unsigned int result = parse_statement(parser, token, quals, expr);
	if (result) return result;
	/* Multi_statement: nonempty step statements separated by commas */
	if (token->type == AZO_TOKEN_COMMA) {
		AZONode *first = parser_peek_last (parser);
		AZONode *group;
		/* Only nonempty step statements can be comma-separated (i.e. not return, break, continue or empty) */
		if (!first || !term_is_nonempty_step_statement (&first->term)) return AZO_PARSER_ERROR_SYNTAX;
		parser_wrap_last_in_statement_group (parser);
		group = parser->current;
		result = parse_remaining_multi_statement (parser, token, 0);
		if (!result) group->term.end = parser_peek_last (parser)->term.end;
		parser_pop (parser);
		if (result) return result;
	}
	/* Parse expression keeps token at closing token */
	if (token->type != AZO_TOKEN_SEMICOLON) {
		/* Repair missing semicolon if the next token clearly starts a new sentence */
		if (token_is_sentence_boundary (parser, token)) {
			/* Log the error but continue as if the semicolon was there */
			parser_report_error (parser, token, AZO_PARSER_ERROR_SEMICOLON_MISSING);
			return AZO_ERROR_NONE;
		}
		return AZO_PARSER_ERROR_SEMICOLON_MISSING;
	}
	azo_tokenizer_get_next_token (&parser->tokenizer, token);
	return result;
}

/*
 * Statement:
 *   Step_statement
 *   return
 *   break
 *   continue
 *   debug (only if HAS_DEBUG_KEYWORD is defined - not part of the language spec)
 */

static unsigned int
parse_statement (AZOParser *parser, AZOToken *token, int quals, AZONode *expr)
{
	unsigned int result;
	/* Return */
	if (azo_token_is_keyword(token, AZO_KEYWORD_RETURN, parser->src)) {
		if ((quals > 0) || expr) return AZO_PARSER_ERROR_SYNTAX;
		return azo_parser_parse_return (parser, token);
	} else if (azo_token_is_keyword(token, AZO_KEYWORD_BREAK, parser->src) || azo_token_is_keyword(token, AZO_KEYWORD_CONTINUE, parser->src)) {
		if ((quals > 0) || expr) return AZO_PARSER_ERROR_SYNTAX;
		AZONode *expr = azo_node_new (AZO_TERM_KEYWORD, azo_token_get_keyword (token, parser->src), token->start, token->end);
		parser_append (parser, expr);
		azo_tokenizer_get_next_token (&parser->tokenizer, token);
		return AZO_ERROR_NONE;
	}
	/* Throw */
	if (azo_token_is_keyword(token, AZO_KEYWORD_THROW, parser->src)) {
		if ((quals > 0) || expr) return AZO_PARSER_ERROR_SYNTAX;
		return parse_throw (parser, token);
	}
	/* Exception declaration (compile-time directive; ';' captured by parse_line) */
	if (azo_token_is_keyword(token, AZO_KEYWORD_EXCEPTION, parser->src)) {
		if ((quals > 0) || expr) return AZO_PARSER_ERROR_SYNTAX;
		return parse_exception_declaration (parser, token);
	}
#ifdef HAS_DEBUG_KEYWORD
	else if (azo_token_is_keyword (token, AZO_KEYWORD_DEBUG, parser->src)) {
		if ((quals > 0) || expr) return AZO_PARSER_ERROR_SYNTAX;
		return parse_debug(parser, token);
	}
#endif
	result = parse_step_statement(parser, token, quals, expr);
	return result;
}

/*
 * Step_statement:
 *   Declaration
 *   Silent_statement
 *     Empty_statement
 *     Assignment
 *     Function_call
 *     Prefix_arithmetic
 *     Suffix_arithmetic
 * 
 * Normally it is terminated by semicolon, except when part of for signature
 * As both callers (::parse_line and ::parse_for) check for proper ending we can be generous here
 */

static unsigned int
parse_step_statement (AZOParser *parser, AZOToken *token, int quals, AZONode *expr)
{
	if (quals < 0) {
		quals = 0;
		int result = parse_qualifiers(parser, token, &quals);
		if (result) return result;
	}
	/* ';' and ')' mark empty block, qualifiers or expression are errors */
	unsigned int start = token->start;
	if (!expr && ((token->type == AZO_TOKEN_SEMICOLON) || (token->type == AZO_TOKEN_RIGHT_PARENTHESIS))) {
		/* EMPTY */
		if ((quals > 0) || expr) return AZO_PARSER_ERROR_SYNTAX;
		AZONode *node = azo_node_new (AZO_TERM_EMPTY, AZO_TERM_GENERIC, token->start, token->start);
		parser_append (parser, node);
		return AZO_ERROR_NONE;
	}
	/* Either Declaration or Silent_statement - both start with expression */
	if (!expr) {
		unsigned int result;
		/* A generic type application (map<...> x) must not be parsed as a comparison */
		if (lookahead_type_then_name (parser, token)) {
			result = parse_type_expression (parser, token);
		} else {
			result = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_COMMA);
		}
		if (result) return result;
	} else {
		parser_append (parser, expr);
	}
	/* If a naked word follows it is declaration (keywords cannot be variable names) */
	if (azo_token_is_bareword(token, parser->src)) {
		return azo_parser_parse_declaration (parser, token, quals);
	}
	/* Silent statement */
	/* No qualifiers allowed */
	if (quals > 0) return AZO_PARSER_ERROR_SYNTAX;
	if (AZO_TOKEN_IS_OPERATOR(token) && azo_operator_is_assignment(AZO_TOKEN_OPERATOR_CODE(token))) {
		/* Assignment */
		return parse_assignment_statement (parser, token);
	}
	/* Function_call and prefix/suffix arithmetic are consumed by expression */
	AZONode *node = parser_peek_last (parser);
	if (!term_is_silent_statement (&node->term)) return AZO_PARSER_ERROR_SYNTAX;
	return AZO_ERROR_NONE;
}

/*
* Return:
*   return [Expression]
*/

static unsigned int
azo_parser_parse_return (AZOParser *parser, AZOToken *token)
{
	AZONode *expr, *val = NULL;
	unsigned int start, end, result;
	start = token->start;
	end = token->end;
	/* After return the token may be EOF */
	azo_tokenizer_get_next_token (&parser->tokenizer, token);
	/* The expression can be omitted before ';', '}' or EOF (nothing else can start a bare return) */
	if ((token->type != AZO_TOKEN_SEMICOLON) && (token->type != AZO_TOKEN_RIGHT_BRACE) && (token->type != AZO_TOKEN_EOF)) {
		result = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_MINIMUM);
		if (result) return result;
		val = parser_detach_last (parser);
		end = val->term.end;
	}
	expr = azo_node_new_with_children (AZO_TERM_KEYWORD, AZO_KEYWORD_RETURN, start, end, 1, val);
	parser_append (parser, expr);
	return AZO_ERROR_NONE;
}

/*
 * Declaration:
 *   Qualifiers Type Single_declaration [, Single_declaration ...]
 *
 * Type expression is already parsed, token is the next after type (should be variable name)
 */

static unsigned int
azo_parser_parse_declaration (AZOParser *parser, AZOToken *token, int quals)
{
	unsigned int result = AZO_ERROR_NONE;
	/* Computation modes are block qualifiers, not declaration qualifiers */
	if (quals & AZO_TERM_FLAG_MODE_MASK) return AZO_PARSER_ERROR_SYNTAX;
	/* Create topmost declaration list */
	AZONode *type = parser_detach_last (parser);
	if (!node_is_type_expression (type)) {
		azo_node_free_tree (type);
		return AZO_PARSER_ERROR_INVALID_TYPE_EXPRESSION;
	}
	AZONode *declr = azo_node_new_with_children (AZO_TERM_DECLARATION_LIST, AZO_TERM_GENERIC, type->term.start, token->end, 1, type);
	declr->term.flags = quals;
	AZONode *last = type;
	/* The first declaration is guaranteed by the caller (a word follows the type) */
	while (1) {
		result = azo_parser_parse_single_declaration (parser, token);
		if (result) {
			azo_node_free_tree (declr);
			return result;
		}
		AZONode *expr = parser_detach_last(parser);
		last->next = expr;
		last = expr;
		declr->term.end = expr->term.end;
		if (token->type != AZO_TOKEN_COMMA) break;
		/* After comma another declaration is required (the following token may be EOF) */
		azo_tokenizer_get_next_token (&parser->tokenizer, token);
	}
	parser_append (parser, declr);
	return result;
}

/*
 * Single_declaration:
 *  Pure_declaration
 *  Declaration_initialization
 *
 * Pure_declaration:
 *  NAME
 *
 * Declaration_initialization:
 *  Pure_declaration = Expression
 * 
 * Token is at variable name
 */

static unsigned int
azo_parser_parse_single_declaration (AZOParser *parser, AZOToken *token)
{
	/* Keywords cannot be variable names */
	if (!azo_token_is_bareword(token, parser->src)) return AZO_PARSER_ERROR_SYNTAX;
	AZONode *left = azo_node_new_reference (AZO_TERM_REFERENCE_VARIABLE, parser->src, token);
	AZONode *right = NULL;
	unsigned int end = left->term.end;
	/* The following token may be EOF */
	azo_tokenizer_get_next_token (&parser->tokenizer, token);
	if (token->type == AZO_TOKEN_ASSIGN) {
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) {
			azo_node_free (left);
			return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		}
		unsigned int result = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_COMMA);
		if (result) {
			azo_node_free (left);
			return result;
		}
		right = parser_detach_last (parser);
		end = right->term.end;
	}
	AZONode *expr = azo_node_new_with_children(AZO_TERM_DECLARATION, AZO_TERM_GENERIC, left->term.start, end, 2, left, right);
	parser_append (parser, expr);
	return AZO_ERROR_NONE;
}

/*
 * Silent_statement:
 *   Empty_statement
 *   Assignment
 *   Function_call
 *   Prefix_arithmetic
 *   Suffix_arithmetic
 */

static unsigned int
azo_parser_parse_silent_statement (AZOParser *parser, AZOToken *token)
{
	AZONode *expr;
	unsigned int result;
	if ((token->type == AZO_TOKEN_SEMICOLON) || (token->type == AZO_TOKEN_RIGHT_PARENTHESIS)) {
		/* EMPTY */
		expr = azo_node_new (AZO_TERM_EMPTY, AZO_TERM_GENERIC, token->start, token->start);
		parser_append (parser, expr);
		return AZO_ERROR_NONE;
	}
	result = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_MINIMUM);
	if (result) return result;
	if (AZO_TOKEN_IS_OPERATOR (token) && azo_operator_is_assignment (AZO_TOKEN_OPERATOR_CODE (token))) {
		/* Assignment */
		return parse_assignment_statement (parser, token);
	}
	expr = parser_peek_last (parser);
	if (!term_is_silent_statement (&expr->term)) return AZO_PARSER_ERROR_SYNTAX;
	return AZO_ERROR_NONE;
}

/*
 * Expression:
 *   Cast_expression
 *     (Primitive_type) [exact | rounded]) Expression
 *   Parenthesized_expression
 *     (Expression)
 *   Naked_expression
 *    LValue
 *      NAME
 *      Expression.NAME
 *      Expression->NAME
 *      Expression[Expression]
 *    RValue
 *      null
 *      this
 *      Literal
 *      New
 *      Lambda
 *      Function_call
 *      Unary_operation
 *      Binary_operation
 *      Prefix_arithmetic
 *      Suffix_arithmetic
 *      Selection
 *
 * Current token is the start of the expression
 * After completing successfully token points past the end of the expression
 * and exactly one node has been appended to the current node (checked by assert)
 */

static unsigned int
azo_parser_parse_expression (AZOParser *parser, AZOToken *token, unsigned int left_precedence)
{
	unsigned int result;
	if (token->type == AZO_TOKEN_EOF) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	if (azo_token_is_keyword (token, AZO_KEYWORD_STATIC, parser->src)) {
		/* Only lambda ca start with 'static' */
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		if (token->type != AZO_TOKEN_LEFT_PARENTHESIS) return AZO_PARSER_ERROR_SYNTAX;
		result = azo_parser_parse_parenthesized_expression(parser, token, 1, left_precedence);
	} else if (token->type == AZO_TOKEN_LEFT_PARENTHESIS) {
		/* Parenthesized_expression */
		result = azo_parser_parse_parenthesized_expression(parser, token, 0, left_precedence);
	} else {
		/* Naked expression */
		result = azo_parser_parse_naked_expression (parser, token, left_precedence);
	}
	return result;
}

/*
* Parenthesized group:
*   (Expression)                                     (parenthesized expression)
*   (Primitive_type) Expression                      (cast - primitive conversions only)
*   (Primitive_type exact) Expression                (cast, throws unless the result is exact)
*   (Primitive_type rounded) Expression              (cast, allows rounding, throws on clamping)
*   (Arguments_definition) [Type] => Lambda_body     (lambda)
*
* The content is parsed with the full expression parser and reinterpreted once
* the token after the expression is known:
*   ')' followed by '=>'    - lambda with a single untyped argument
*   ',' or NAME             - lambda argument list (continued as argument definitions)
*   ')' followed by else    - parenthesized expression or primitive cast
* An empty () is only legal as a lambda argument list
* The return type may only be given if the argument list is empty or all
* arguments are typed
*
* The exact cast rule: the parenthesized content is a single primitive type name
* (optionally followed by a cast qualifier) and it is followed by an expression.
* (Type) with a class type is not a cast - class/interface conversions use the 'as' operator
*
* Current token is the opening parenthesis
* After completing token points past the closing parenthesis (or the lambda body)
*/

static unsigned int
azo_parser_parse_parenthesized_expression (AZOParser *parser, AZOToken *token, unsigned int is_static, unsigned int left_precedence)
{
	unsigned int result;
	unsigned int start = token->start;
	unsigned int inner_keyword;
	unsigned int primitive;
	uint16_t flags = 0;
	AZONode *expr;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* () is only legal as an (empty) lambda argument list */
	if (token->type == AZO_TOKEN_RIGHT_PARENTHESIS) {
		AZONode *list = azo_node_new (AZO_TERM_LIST, AZO_TERM_GENERIC, start, token->end);
		parser_append (parser, list);
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		return parse_lambda (parser, token, left_precedence, start, 1, is_static);
	}
	/* Remember whether the content starts with a primitive type name (cast check) */
	inner_keyword = azo_token_get_keyword (token, parser->src);
	/* The first item is parsed as an expression - whether it is a parenthesized
	 * expression or a lambda argument is decided by the following token.
	 * A typed argument (string[] coll, az.list<string> coll) is a type expression,
	 * which the general expression parser cannot handle ('[' and '<' would be
	 * consumed as subscript/comparison), so parse it as a type when the shape
	 * matches a type followed by a bareword argument name */
	if (lookahead_type_then_name (parser, token)) {
		result = parse_type_expression (parser, token);
	} else {
		result = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_COMMA);
	}
	if (result) return result;
	/* A variadic argument - the ellipsis follows the element type (Type... NAME) */
	unsigned int first_is_vararg = 0;
	if (AZO_TOKEN_IS_OPERATOR (token) && (AZO_TOKEN_OPERATOR_CODE (token) == AZO_OPERATOR_ELLIPSIS)) {
		first_is_vararg = 1;
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	}
	if (first_is_vararg || (token->type == AZO_TOKEN_COMMA) || ((token->type == AZO_TOKEN_WORD) && (azo_token_get_keyword (token, parser->src) == AZO_KEYWORD_NONE))) {
		/* Lambda argument list */
		AZONode *first, *decl, *list;
		unsigned int any_typed = 0, any_untyped = 0;
		/* The first expression becomes the first argument */
		first = parser_detach_last (parser);
		if (first_is_vararg) {
			/* Typed variadic argument - the expression is the element type, the token is the argument name */
			if ((token->type != AZO_TOKEN_WORD) || (azo_token_get_keyword (token, parser->src) != AZO_KEYWORD_NONE)) {
				/* Varargs need an explicit type (use any... for heterogeneous arguments) */
				azo_node_free_tree (first);
				return AZO_PARSER_ERROR_SYNTAX;
			}
			AZONode *name = azo_node_new_reference (AZO_TERM_REFERENCE_VARIABLE, parser->src, token);
			decl = azo_node_new_with_children (AZO_TERM_ARGUMENT_DECLARATION, AZO_TERM_ARGUMENT_DECLARATION_VARARG, first->term.start, token->end, 2, first, name);
			any_typed = 1;
			if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) {
				azo_node_free_tree (decl);
				return AZO_PARSER_ERROR_UNEXPECTED_EOF;
			}
			if (token->type == AZO_TOKEN_COMMA) {
				/* A variadic argument has to be the last one */
				azo_node_free_tree (decl);
				return AZO_PARSER_ERROR_SYNTAX;
			}
		} else if (token->type == AZO_TOKEN_COMMA) {
			/* Untyped argument */
			decl = azo_node_new_with_children (AZO_TERM_ARGUMENT_DECLARATION, AZO_TERM_GENERIC, first->term.start, first->term.end, 2,
				azo_node_new (AZO_TERM_EMPTY, AZO_TERM_GENERIC, first->term.start, first->term.start), first);
			any_untyped = 1;
		} else {
			/* Typed argument - the expression is the type, the token is the argument name */
			AZONode *name = azo_node_new_reference (AZO_TERM_REFERENCE_VARIABLE, parser->src, token);
			decl = azo_node_new_with_children (AZO_TERM_ARGUMENT_DECLARATION, AZO_TERM_GENERIC, first->term.start, token->end, 2, first, name);
			any_typed = 1;
			if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) {
				azo_node_free_tree (decl);
				return AZO_PARSER_ERROR_UNEXPECTED_EOF;
			}
		}
		list = azo_node_new (AZO_TERM_LIST, AZO_TERM_GENERIC, start, token->end);
		parser_push (parser, list);
		parser_append (parser, decl);
		result = continue_arguments_definition (parser, token, &any_typed, &any_untyped);
		/* If any argument is typed all arguments have to be typed */
		if (!result && (any_typed && any_untyped)) result = AZO_PARSER_ERROR_SYNTAX;
		if (!result && (token->type == AZO_TOKEN_EOF)) result = AZO_PARSER_ERROR_UNEXPECTED_EOF;
		if (!result && (token->type != AZO_TOKEN_RIGHT_PARENTHESIS)) result = AZO_PARSER_ERROR_SYNTAX;
		if (result) {
			parser_pop (parser);
			parser_detach_last (parser);
			azo_node_free_tree (list);
			return result;
		}
		list->term.end = token->end;
		azo_tokenizer_get_next_token (&parser->tokenizer, token);
		parser_pop (parser);
		/* A multi-item or typed list is not an expression - it can only be a lambda argument list */
		return parse_lambda (parser, token, left_precedence, start, any_typed, is_static);
	}
	expr = parser_peek_last (parser);
	/* The content is exactly the primitive type name (references are single words) */
	primitive = (expr->term.type == AZO_TERM_REFERENCE) && (expr->term.subtype == AZO_TERM_REFERENCE_VARIABLE) &&
		AZO_KEYWORD_IS_PRIMITIVE_TYPE (inner_keyword);
	/* Cast qualifiers */
	if (primitive) {
		if (azo_token_is_keyword (token, AZO_KEYWORD_EXACT, parser->src)) {
			flags |= AZO_TERM_FLAG_EXACT;
			if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		}
	}
	if (token->type == AZO_TOKEN_EOF) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	if (token->type != AZO_TOKEN_RIGHT_PARENTHESIS) return AZO_PARSER_ERROR_SYNTAX;
	unsigned int list_end = token->end;
	azo_tokenizer_get_next_token (&parser->tokenizer, token);
	if (AZO_TOKEN_IS_OPERATOR (token) && (AZO_TOKEN_OPERATOR_CODE (token) == AZO_OPERATOR_LAMBDA)) {
		/* Lambda with a single untyped argument */
		AZONode *arg, *decl, *list;
		if (flags) return AZO_PARSER_ERROR_SYNTAX;
		arg = parser_detach_last (parser);
		decl = azo_node_new_with_children (AZO_TERM_ARGUMENT_DECLARATION, AZO_TERM_GENERIC, arg->term.start, arg->term.end, 2,
			azo_node_new (AZO_TERM_EMPTY, AZO_TERM_GENERIC, arg->term.start, arg->term.start), arg);
		list = azo_node_new_with_children (AZO_TERM_LIST, AZO_TERM_GENERIC, start, list_end, 1, decl);
		parser_append (parser, list);
		return parse_lambda (parser, token, left_precedence, start, 0, is_static);
	}
	if (primitive && token_can_start_expression (parser, token)) {
		/* Primitive cast - (primitive [qualifier]) expression */
		result = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_CAST);
		if (result) return result;
		AZONode *right = parser_detach_last (parser);
		AZONode *left = parser_detach_last (parser);
		AZONode *cast_expr = azo_node_new_with_children(AZO_TERM_CAST, AZO_TERM_CAST_CONVERT, start, right->term.end, 2, left, right);
		cast_expr->term.flags = flags;
		parser_append (parser, cast_expr);
	} else if (flags) {
		/* Cast qualifier without cast operand */
		return AZO_PARSER_ERROR_SYNTAX;
	}
	return azo_parser_continue_expression (parser, token, left_precedence);
}

/*
 * Mode_expression:
 *   finite (Expression)
 *   wrap (Expression)
 *   saturate (Expression)
 *
 * Mode expressions are prefix-like and yield the operand value; the mode is
 * carried in term.flags. The operand is a parenthesized expression, so it is
 * parsed manually (not via the parenthesized-expression helper, which would
 * consume a following postfix operator before we can wrap the operand).
 *
 * Current token is the mode keyword.
 */

static unsigned int
parse_mode_expression (AZOParser *parser, AZOToken *token, unsigned int mode_flag, unsigned int left_precedence)
{
	unsigned int start = token->start;
	unsigned int result;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	if (token->type != AZO_TOKEN_LEFT_PARENTHESIS) return AZO_PARSER_ERROR_SYNTAX;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	result = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_COMMA);
	if (result) return result;
	if (token->type != AZO_TOKEN_RIGHT_PARENTHESIS) return AZO_PARSER_ERROR_SYNTAX;
	unsigned int end = token->end;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	AZONode *op = parser_detach_last (parser);
	AZONode *expr = azo_node_new_with_children (AZO_TERM_MODE_EXPRESSION, AZO_TERM_GENERIC, start, end, 1, op);
	expr->term.flags = mode_flag;
	parser_append (parser, expr);
	return azo_parser_continue_expression (parser, token, left_precedence);
}

/*
 * Keyword_expression:
 *   null
 *   this
 *   true
 *   false
 *   new
 *   function
 *   Primitive_type (evaluates to its class)
 *
 * Keywords that can start an expression
 *
 * Current token is the keyword
 */

static unsigned int
parse_keyword_expression (AZOParser *parser, AZOToken *token, unsigned int keyword, unsigned int left_precedence)
{
	AZONode *expr;
	unsigned int result;
	/* Keywords with their own (self-appending) parse functions */
	if (keyword == AZO_KEYWORD_NEW) {
		result = parse_new (parser, token);
		if (result) return result;
		return azo_parser_continue_expression (parser, token, left_precedence);
	}
	/* Keywords producing a value node */
	switch (keyword) {
		case AZO_KEYWORD_NULL:
			expr = azo_node_new (AZO_TERM_CONSTANT, AZO_TERM_GENERIC, token->start, token->end);
			expr->type = AZ_TYPE_NONE;
			break;
		case AZO_KEYWORD_THIS:
			expr = azo_node_new (AZO_TERM_KEYWORD, AZO_KEYWORD_THIS, token->start, token->end);
			break;
		case AZO_KEYWORD_TRUE:
		case AZO_KEYWORD_FALSE:
			expr = azo_node_new (AZO_TERM_CONSTANT, AZO_TERM_GENERIC, token->start, token->end);
			expr->type = AZ_TYPE_BOOLEAN;
			az_packed_value_set_boolean (&expr->value, keyword == AZO_KEYWORD_TRUE);
			break;
		case AZO_KEYWORD_COMPLEX: {
			/* complex float / complex double are two-word type names */
			unsigned int start = token->start;
			if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
			if (azo_token_is_keyword (token, AZO_KEYWORD_FLOAT, parser->src)) {
				expr = new_named_reference (AZO_TERM_REFERENCE_VARIABLE, start, token->end, "complex float");
			} else if (azo_token_is_keyword (token, AZO_KEYWORD_DOUBLE, parser->src)) {
				expr = new_named_reference (AZO_TERM_REFERENCE_VARIABLE, start, token->end, "complex double");
			} else {
				/* Keep the offending token as anchor for error recovery */
				return AZO_PARSER_ERROR_SYNTAX;
			}
			break;
		}
		case AZO_KEYWORD_FINITE:
		case AZO_KEYWORD_SATURATE:
		case AZO_KEYWORD_WRAP: {
			unsigned int mode_flag = (keyword == AZO_KEYWORD_FINITE) ? AZO_TERM_FLAG_FINITE :
				((keyword == AZO_KEYWORD_SATURATE) ? AZO_TERM_FLAG_SATURATE : AZO_TERM_FLAG_WRAP);
			return parse_mode_expression (parser, token, mode_flag, left_precedence);
		}
		default:
			if (AZO_KEYWORD_IS_PRIMITIVE_TYPE (keyword)) {
				/* Primitive type names evaluate to their class */
				expr = azo_node_new_reference (AZO_TERM_REFERENCE_VARIABLE, parser->src, token);
				break;
			}
			/* Keywords that cannot start an expression - keep the offending token as anchor */
			return AZO_PARSER_ERROR_INVALID_START_OF_EXPRESSION;
	}
	parser_append (parser, expr);
	azo_tokenizer_get_next_token (&parser->tokenizer, token);
	return azo_parser_continue_expression (parser, token, left_precedence);
}

/*
 * Naked_expression:
 *   Literal
 *   Keyword_expression
 *   Variable_reference
 *   Member_reference
 *   Array_reference
 *   Function_call
 *   Operation
 */

static unsigned int
azo_parser_parse_naked_expression (AZOParser *parser, AZOToken *token, unsigned int left_precedence)
{
	AZONode *expr = NULL;
	unsigned int result;
	if (token->type == AZO_TOKEN_EOF) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	if (AZO_TOKEN_IS_WORD(token)) {
		unsigned int keyword = azo_token_get_keyword(token, parser->src);
		if (keyword != AZO_KEYWORD_NONE) return parse_keyword_expression (parser, token, keyword, left_precedence);
		/* Bareword */
		/* Variable reference */
		expr = azo_node_new_reference (AZO_TERM_REFERENCE_VARIABLE, parser->src, token);
	} else if (AZO_TOKEN_IS_NUMBER (token)) {
		expr = azo_node_new_number (parser->src, token);
	} else if (token->type == AZO_TOKEN_TEXT) {
		/* String literal */
		expr = azo_node_new_text (parser->src, token);
	} else if (token->type == AZO_TOKEN_LEFT_BRACE) {
		/* Array literal */
		result = parse_array_literal (parser, token);
		if (result) return result;
	} else if (AZO_TOKEN_IS_OPERATOR (token)) {
		result = azo_parser_parse_prefix_expression (parser, token);
		if (result) return result;
	} else {
		/* Everything else (separators, closing brackets, INVALID) cannot start an expression */
		/* Keep the offending token as anchor for error recovery */
		return AZO_PARSER_ERROR_INVALID_START_OF_EXPRESSION;
	}
	if (expr) {
		parser_append (parser, expr);
		azo_tokenizer_get_next_token (&parser->tokenizer, token);
	}
	return azo_parser_continue_expression (parser, token, left_precedence);
}

/*
 * Member:
 *   Variable_reference
 *   Member_reference
 *   Array_reference
 *   Function_call
 *   Operation
 */

static unsigned int
azo_parser_parse_member (AZOParser *parser, AZOToken *token, unsigned int left_precedence)
{
	AZONode *expr = NULL;
	unsigned int result;
	if (token->type == AZO_TOKEN_EOF) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* We allow keywords as members because we do not have control over az property names */
	if (token->type == AZO_TOKEN_WORD /* && (azo_token_get_keyword (token, parser->src) == AZO_KEYWORD_NONE) */) {
		/* Variable reference (keywords cannot be references) */
		expr = azo_node_new_reference (AZO_TERM_REFERENCE_MEMBER, parser->src, token);
		/* fixme: Allowed next - operator/function/array */
	} else {
		/* Keep the offending token as anchor for error recovery */
		return AZO_PARSER_ERROR_INVALID_START_OF_EXPRESSION;
	}
	if (expr) {
		parser_append (parser, expr);
		azo_tokenizer_get_next_token (&parser->tokenizer, token);
	}
	return azo_parser_continue_expression (parser, token, left_precedence);
}

static unsigned int
azo_parser_continue_expression (AZOParser *parser, AZOToken *token, unsigned int left_precedence)
{
	/* If operator or ( or [ is following analyze whether we have to proceed further */
	while (token->type != AZO_TOKEN_EOF) {
		unsigned int error;
		if (AZO_TOKEN_IS_OPERATOR (token)) {
			unsigned int op, rightprecedence;
			op = AZO_TOKEN_OPERATOR_CODE (token);
			/* Assignment operators are not expression operators - they terminate the expression (handled at statement level) */
			if (azo_operator_is_assignment (op)) break;
			rightprecedence = azo_operator_get_left_precedence (op);
			if (rightprecedence > left_precedence) {
				error = parse_operator (parser, token);
				if (error) return error;
			} else {
				break;
			}
		} else if (azo_token_is_keyword (token, AZO_KEYWORD_IS, parser->src) || azo_token_is_keyword (token, AZO_KEYWORD_IMPLEMENTS, parser->src) || azo_token_is_keyword (token, AZO_KEYWORD_AS, parser->src)) {
			if (left_precedence < AZO_PRECEDENCE_TYPE) {
				error = parse_type_operator (parser, token);
				if (error) return error;
			} else {
				break;
			}
		} else if ((token->type == AZO_TOKEN_LEFT_PARENTHESIS) && (left_precedence < AZO_PRECEDENCE_FUNCTION)) {
			/* Function call */
			error = parse_function_call (parser, token);
			if (error) return error;
		} else if ((token->type == AZO_TOKEN_LEFT_BRACKET) && (left_precedence < AZO_PRECEDENCE_ARRAY)) {
			/* Array */
			error = parse_array_element (parser, token);
			if (error) return error;
		} else if ((token->type == AZO_TOKEN_LEFT_BRACE) && (left_precedence < AZO_PRECEDENCE_FUNCTION)) {
			/* Member block */
			error = parse_member_block (parser, token, left_precedence);
			if (error) return error;
		} else {
			/* Everything else terminates expression */
			break;
		}
	}
	return AZO_ERROR_NONE;
}

static unsigned int
azo_parser_parse_prefix_expression (AZOParser *parser, AZOToken *token)
{
	AZONode *expr, *right;
	unsigned int start, error;
	int subtype;
	/* Unary prefix operators are processed here */
	subtype = azo_token_get_prefix_term (token);
	if (subtype < 0) {
		/* Binary or tertiary operator at first position of expression */
		/* Keep the offending token as anchor for error recovery */
		return AZO_PARSER_ERROR_INVALID_START_OF_EXPRESSION;
	}
	start = token->start;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	error = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_UNARY);
	if (error) return error;
	right = parser_detach_last (parser);
	/* Prefix ++/-- of a postfix ++/-- (++a++) is rejected: the two are different
	 * operations and the combination is ambiguous. Unary +/- of a postfix
	 * (-a++) is legal */
	if (((subtype == AZO_TERM_PREFIX_INCREMENT) || (subtype == AZO_TERM_PREFIX_DECREMENT)) &&
		(right->term.type == AZO_TERM_SUFFIX) &&
		((right->term.subtype == AZO_TERM_SUFFIX_INCREMENT) || (right->term.subtype == AZO_TERM_SUFFIX_DECREMENT))) {
		azo_node_free_tree (right);
		return AZO_PARSER_ERROR_SYNTAX;
	}
	expr = azo_node_new_with_children (AZO_TERM_PREFIX, subtype, start, right->term.end, 1, right);
	parser_append (parser, expr);
	return AZO_ERROR_NONE;
}

/* Whether the term is an assignable LValue (variable/member reference or array element) */

static unsigned int
term_is_lvalue (AZOTerm *term)
{
	return (term->type == AZO_TERM_REFERENCE) || (term->type == AZO_TERM_ARRAY_ELEMENT);
}

/*
 * Assignment:
 *   LValue = Expression
 *   LValue = LValue [= LValue ...] = Expression
 *
 * Only the plain = chains
 * The LHS is already parsed (last node in the parser)
 * Current token is the assignment operator
 */

static unsigned int
parse_assignment_statement (AZOParser *parser, AZOToken *token)
{
	int subtype = azo_token_get_assignment_term (token);
	AZONode *left = parser_detach_last (parser);
	if (!term_is_lvalue (&left->term)) {
		azo_node_free_tree (left);
		return AZO_PARSER_ERROR_SYNTAX;
	}
	unsigned int start = left->term.start;
	AZONode *last = left;
	AZONode *right = NULL;
	while (1) {
		unsigned int result;
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) {
			azo_node_free_chain (left);
			return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		}
		result = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_MINIMUM);
		if (result) {
			azo_node_free_chain (left);
			return result;
		}
		right = parser_detach_last (parser);
		/* Chained assignment continues only when both the statement and the next operator are plain = */
		last->next = right;
		if ((subtype != AZO_TERM_ASSIGN_PLAIN) || !AZO_TOKEN_IS_OPERATOR (token) || (AZO_TOKEN_OPERATOR_CODE (token) != AZO_OPERATOR_ASSIGN)) break;
		/* In a chain the RHS becomes the next target, so it has to be an LValue */
		if (!term_is_lvalue (&right->term)) {
			azo_node_free_chain (left);
			return AZO_PARSER_ERROR_SYNTAX;
		}
		last = right;
	}
	if (AZO_NODE_IS(last, AZO_TERM_REFERENCE, AZO_TERM_REFERENCE_PROPERTY) || AZO_NODE_IS(last, AZO_TERM_REFERENCE, AZO_TERM_REFERENCE_ATTRIBUTE)) {
		/* The last LValue in chain is a property/member reference */
		if (AZO_NODE_IS(right, AZO_TERM_FUNCTION, AZO_TERM_LAMBDA) && !(right->term.flags & AZO_TERM_FLAG_STATIC)) {
			/* If non-static function is assigned to property/attribute wrap the
			 * lambda body into a member block (this == assignment target) */
			AZONode *body = right->children->next->next;
			assert (body->term.type == AZO_TERM_BLOCK);
			AZONode *this_node = azo_node_duplicate_tree(last->children);
			AZONode *mb_node = azo_node_new_with_children(AZO_TERM_MEMBER_BLOCK, AZO_TERM_GENERIC, last->term.start, last->term.end, 2, this_node, body);
			right->children->next->next = mb_node;
			// azo_node_print_info(last, stdout, parser->src, 0);
		}
	}
	/* Children are target(s) followed by the value (the chain is built manually because of its variable size) */
	AZONode *expr = azo_node_new (AZO_TERM_ASSIGN, subtype, start, right->term.end);
	expr->children = left;
	parser_append (parser, expr);
	return AZO_ERROR_NONE;
}

/*
 * Parse operator and append expression to parser
 *
 * Assignment operators are not parsed here - they terminate the expression
 * and are handled at statement level (parse_assignment_statement)
 *
 * Current token is operator
 * After completing token points after the end of RHS expression
 */

static unsigned int
parse_operator (AZOParser *parser, AZOToken *token)
{
	AZONode *left, *right, *expr;
	int subtype, precendence;
	unsigned int end, error;

	subtype = AZO_TOKEN_OPERATOR_CODE (token);
	precendence = azo_operator_get_right_precedence (subtype);
	end = token->end;
	/* Save the operator token for term resolution (token will advance past the expression) */
	AZOToken optoken = *token;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;

	if (subtype == AZO_OPERATOR_DOT) {
		/* Member reference */
		error = azo_parser_parse_member (parser, token, precendence);
		if (error) return error;
		right = parser_detach_last (parser);
		if (right->term.type == AZO_TERM_REFERENCE) {
			/* ref.ref construct */
			left = parser_detach_last (parser);
			expr = azo_node_new_with_children(AZO_TERM_REFERENCE, AZO_TERM_REFERENCE_PROPERTY, left->term.start, right->term.end, 2, left, right);
			parser_append (parser, expr);
		} else {
			return AZO_PARSER_ERROR_SYNTAX;
		}
		return AZO_ERROR_NONE;
	} else if (subtype == AZO_OPERATOR_ARROW) {
		/* Member reference */
		error = azo_parser_parse_member (parser, token, precendence);
		if (error) return error;
		right = parser_detach_last (parser);
		if (right->term.type == AZO_TERM_REFERENCE) {
			/* ref->ref construct */
			left = parser_detach_last (parser);
			expr = azo_node_new_with_children(AZO_TERM_REFERENCE, AZO_TERM_REFERENCE_ATTRIBUTE, left->term.start, right->term.end, 2, left, right);
			parser_append (parser, expr);
		} else {
			return AZO_PARSER_ERROR_SYNTAX;
		}
		return AZO_ERROR_NONE;
	}
	if (azo_operator_is_comparison (subtype)) {
		error = azo_parser_parse_expression (parser, token, precendence);
		if (error) return error;
		right = parser_detach_last (parser);
		left = parser_detach_last (parser);
		subtype = azo_token_get_comparison_term(&optoken);
		expr = azo_node_new_with_children(AZO_TERM_COMPARISON, subtype, left->term.start, right->term.end, 2, left, right);
		parser_append (parser, expr);
		return AZO_ERROR_NONE;
	}
	if (azo_operator_is_arithmetic (subtype)) {
		error = azo_parser_parse_expression (parser, token, precendence);
		if (error) return error;
		right = parser_detach_last (parser);
		left = parser_detach_last (parser);
		subtype = azo_token_get_binary_term(&optoken);
		expr = azo_node_new_with_children(AZO_TERM_BINARY, subtype, left->term.start, right->term.end, 2, left, right);
		parser_append (parser, expr);
		return AZO_ERROR_NONE;
	}
	if (subtype == AZO_OPERATOR_PLUSPLUS) {
		left = parser_detach_last (parser);
		expr = azo_node_new_with_children (AZO_TERM_SUFFIX, AZO_TERM_SUFFIX_INCREMENT, left->term.start, end, 1, left);
		parser_append (parser, expr);
		return AZO_ERROR_NONE;
	}
	if (subtype == AZO_OPERATOR_MINUSMINUS) {
		left = parser_detach_last (parser);
		expr = azo_node_new_with_children (AZO_TERM_SUFFIX, AZO_TERM_SUFFIX_DECREMENT, left->term.start, end, 1, left);
		parser_append (parser, expr);
		return AZO_ERROR_NONE;
	}
	if (subtype == AZO_OPERATOR_QUESTION) {
		/* Ternary selection - CONDITION ? TRUE_EXPRESSION : FALSE_EXPRESSION */
		AZONode *cond, *iftrue, *iffalse;
		unsigned int qend;
		cond = parser_detach_last (parser);
		/* True expression (stops at the colon - it is not an operator) */
		error = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_COMMA);
		if (error) {
			azo_node_free_tree (cond);
			return error;
		}
		iftrue = parser_detach_last (parser);
		if (!AZO_TOKEN_IS_OPERATOR (token) || (AZO_TOKEN_OPERATOR_CODE (token) != AZO_OPERATOR_COLON)) {
			azo_node_free_tree (iftrue);
			azo_node_free_tree (cond);
			return AZO_PARSER_ERROR_SYNTAX;
		}
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) {
			azo_node_free_tree (iftrue);
			azo_node_free_tree (cond);
			return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		}
		/* False expression (right-associative - a ? b : c ? d : e groups as a ? b : (c ? d : e)) */
		error = azo_parser_parse_expression (parser, token, precendence);
		if (error) {
			azo_node_free_tree (iftrue);
			azo_node_free_tree (cond);
			return error;
		}
		iffalse = parser_detach_last (parser);
		qend = iffalse->term.end;
		expr = azo_node_new_with_children (AZO_TERM_SELECT, AZO_TERM_GENERIC, cond->term.start, qend, 3, cond, iftrue, iffalse);
		parser_append (parser, expr);
		return AZO_ERROR_NONE;
	}
	/* Everything else (arrow, comma, ...) is not a valid expression operator */
	return AZO_PARSER_ERROR_SYNTAX;
}

/*
* Parse a type operator and append the expression to parser
*   Expression is Expression         (type test - boolean result)
*   Expression implements Expression (interface test - boolean result)
*   Expression as Expression         (checked class/interface conversion)
*
* is/implements produce an AZO_TERM_TEST node, as produces AZO_TERM_CAST with
* subtype CAST_AS (primitive conversions are the (type) expression cast, CAST_CONVERT)
*
* Current token is the operator keyword
* After completing token points after the end of RHS expression
*/

static unsigned int
parse_type_operator (AZOParser *parser, AZOToken *token)
{
	unsigned int end, error;

	unsigned int type, subtype;
	if (azo_token_is_keyword (token, AZO_KEYWORD_IS, parser->src)) {
		type = AZO_TERM_TEST;
		subtype = AZO_TERM_TEST_IS;
	} else if (azo_token_is_keyword (token, AZO_KEYWORD_IMPLEMENTS, parser->src)) {
		type = AZO_TERM_TEST;
		subtype = AZO_TERM_TEST_IMPLEMENTS;
	} else if (azo_token_is_keyword (token, AZO_KEYWORD_AS, parser->src)) {
		type = AZO_TERM_CAST;
		subtype = AZO_TERM_CAST_AS;
	} else {
		return AZO_PARSER_ERROR_SYNTAX;
	}
	end = token->end;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* The right operand is a type expression (is/implements/as - a generic type such as
	 * array<int32> resolves here), so it is parsed as a type, not a general expression */
	error = parse_type_expression (parser, token);
	if (error) return error;
	AZONode *right = parser_detach_last (parser);
	AZONode *left = parser_detach_last (parser);
	AZONode *expr;
	if (type == AZO_TERM_TEST) {
		/* TEST children: [value, type] */
		expr = azo_node_new_with_children (type, subtype, left->term.start, right->term.end, 2, left, right);
	} else {
		/* CAST children: [type, value] - the same layout as the primitive (type) cast */
		expr = azo_node_new_with_children (type, subtype, left->term.start, right->term.end, 2, right, left);
	}
	parser_append (parser, expr);
	return AZO_ERROR_NONE;
}

/*
 * Parse comma-separated expressions into the current node, until the terminator
 * token (')' or '}') is reached
 *
 * Current token is at the first expression or the terminator
 * After completing token is at the terminator (not consumed)
 */

static unsigned int
parse_expression_list (AZOParser *parser, AZOToken *token, unsigned int terminator)
{
	unsigned int error;
	if (token->type == terminator) return AZO_ERROR_NONE;
	while (1) {
		error = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_COMMA);
		if (error) return error;
		if (token->type == AZO_TOKEN_EOF) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		if (token->type == terminator) return AZO_ERROR_NONE;
		if (token->type != AZO_TOKEN_COMMA) return AZO_PARSER_ERROR_SYNTAX;
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	}
}

/*
* Parse list of function arguments into LIST expression
*   ([ARGUMENT [, ARGUMENT ...]])
*
* Current token points to the opening parenthesis
* After completing token points past the closing parenthesis
*/

static unsigned int
parse_list (AZOParser *parser, AZOToken *token)
{
	unsigned int start, error;
	start = token->start;
	/* ( */
	if (token->type == AZO_TOKEN_EOF) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	if (token->type != AZO_TOKEN_LEFT_PARENTHESIS) return AZO_PARSER_ERROR_SYNTAX;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;

	AZONode *expr = azo_node_new (AZO_TERM_LIST, AZO_TERM_GENERIC, start, token->end);
	parser_push (parser, expr);
	error = parse_expression_list (parser, token, AZO_TOKEN_RIGHT_PARENTHESIS);
	if (error) {
		parser_pop (parser);
		parser_detach_last (parser);
		azo_node_free_tree (expr);
		return error;
	}
	/* Argument lists have to fit the run-time signature (AZO_FUNCTION_MAX_ARGS slots) */
	unsigned int n_args = 0;
	for (AZONode *a = expr->children; a; a = a->next) n_args += 1;
	if (n_args > AZO_FUNCTION_MAX_ARGS) {
		parser_pop (parser);
		parser_detach_last (parser);
		azo_node_free_tree (expr);
		return AZO_PARSER_ERROR_TOO_MANY_ARGUMENTS;
	}
	expr->term.end = token->end;
	azo_tokenizer_get_next_token (&parser->tokenizer, token);
	parser_pop (parser);
	return AZO_ERROR_NONE;
}

/*
* Parse function call
*   Expression(ARGUMENTS)
*
* The callee expression is already parsed (last node on the stack)
* Current token points to the opening parenthesis
* After completing token points past the closing parenthesis
*/

static unsigned int
parse_function_call (AZOParser *parser, AZOToken *token)
{
	unsigned int error = parse_list (parser, token);
	if (error) {
		return error;
	}
	AZONode *right = parser_detach_last (parser);
	AZONode *left = parser_detach_last (parser);
	AZONode *expr = azo_node_new_with_children (AZO_TERM_FUNCTION_CALL, AZO_TERM_FUNCTION_CALL_PLAIN, left->term.start, right->term.end, 2, left, right);
	parser_append (parser, expr);
	return AZO_ERROR_NONE;
}

/*
 * Type expressions (language.txt: Type_expression)
 *   Type_path [Generic_arguments] [Array_dimensions ...]
 *
 * The head name path is parsed at function precedence so the expression parser
 * consumes '.' (dot binds tighter) but stops before '<' (comparison) and '['
 * (subscript), leaving them for the generic argument list and array shorthand.
 * This keeps '<' unambiguous in a type position. A trailing [] is sugar for the
 * array generic (int32[] is array<int32>).
 */

static unsigned int
token_is_angle_open (const AZOToken *token)
{
	return AZO_TOKEN_IS_OPERATOR (token) && (AZO_TOKEN_OPERATOR_CODE (token) == AZO_OPERATOR_LT);
}

static unsigned int
token_is_empty_subscript (AZOParser *parser, const AZOToken *token)
{
	if (token->type != AZO_TOKEN_LEFT_BRACKET) return 0;
	AZOToken next = *token;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, &next)) return 0;
	return next.type == AZO_TOKEN_RIGHT_BRACKET;
}

/* Close one level of generic arguments. '>>' (two closers) is split: one '>' closes
 * this level and the second is left as the current token for the enclosing level. */
static unsigned int
close_generic_angle (AZOParser *parser, AZOToken *token)
{
	if (!AZO_TOKEN_IS_OPERATOR (token)) return AZO_PARSER_ERROR_SYNTAX;
	unsigned int op = AZO_TOKEN_OPERATOR_CODE (token);
	if (op == AZO_OPERATOR_GT) {
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		return AZO_ERROR_NONE;
	}
	if (op == AZO_OPERATOR_SHIFT_RIGHT) {
		unsigned int s = token->start;
		token->start = s + 1;
		token->end = s + 2;
		token->type = AZO_TOKEN_OPERATOR | AZO_OPERATOR_GT;
		return AZO_ERROR_NONE;
	}
	return AZO_PARSER_ERROR_SYNTAX;
}

/* Generic_arguments: < Type_expression [, Type_expression ...] >
 * The head type is already on the parser stack; each argument is appended. */
static unsigned int
parse_generic_arguments (AZOParser *parser, AZOToken *token)
{
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	unsigned int n_args = 0;
	unsigned int error = parse_type_expression (parser, token);
	if (error) return error;
	n_args += 1;
	while (token->type == AZO_TOKEN_COMMA) {
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		error = parse_type_expression (parser, token);
		if (error) return error;
		n_args += 1;
	}
	unsigned int end = token->start;
	error = close_generic_angle (parser, token);
	if (error) return error;
	if (n_args > 255) return AZO_PARSER_ERROR_SYNTAX;
	AZONode *nodes[256];
	for (unsigned int i = n_args; i > 0; i--) nodes[i] = parser_detach_last (parser);
	nodes[0] = parser_detach_last (parser);
	AZONode *app = azo_node_new (AZO_TERM_TYPE_SIGNATURE, AZO_TERM_GENERIC, nodes[0]->term.start, end);
	AZONode *last = NULL;
	for (unsigned int i = 0; i <= n_args; i++) {
		if (!last) app->children = nodes[i];
		else last->next = nodes[i];
		last = nodes[i];
	}
	parser_append (parser, app);
	return AZO_ERROR_NONE;
}

/* Array shorthand: [] wraps the current type (on the stack) into array<Type> */
static unsigned int
parse_array_shorthand (AZOParser *parser, AZOToken *token)
{
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	if (token->type != AZO_TOKEN_RIGHT_BRACKET) return AZO_PARSER_ERROR_SYNTAX;
	unsigned int end = token->end;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	AZONode *inner = parser_detach_last (parser);
	AZONode *array_head = new_named_reference (AZO_TERM_REFERENCE_VARIABLE, inner->term.start, inner->term.end, "array");
	AZONode *app = azo_node_new_with_children (AZO_TERM_TYPE_SIGNATURE, AZO_TERM_GENERIC, inner->term.start, end, 2, array_head, inner);
	parser_append (parser, app);
	return AZO_ERROR_NONE;
}

/* Parse a type name path: WORD [. NAME ...]. Unlike the general expression parser this
 * stops at '<', '[' and ',' (type-argument syntax) which an expression parse would
 * consume as comparison/subscript/comma. Handles the two-word complex type names. */
static unsigned int
parse_type_path (AZOParser *parser, AZOToken *token, AZONode **result)
{
	if (!AZO_TOKEN_IS_WORD (token)) return AZO_PARSER_ERROR_INVALID_TYPE_EXPRESSION;
	unsigned int kw = azo_token_get_keyword (token, parser->src);
	if ((kw != AZO_KEYWORD_NONE) && !AZO_KEYWORD_IS_PRIMITIVE_TYPE (kw)) return AZO_PARSER_ERROR_INVALID_TYPE_EXPRESSION;
	unsigned int start = token->start, end = token->end;
	AZONode *node;
	if (kw == AZO_KEYWORD_COMPLEX) {
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		unsigned int kw2 = azo_token_get_keyword (token, parser->src);
		if ((kw2 != AZO_KEYWORD_FLOAT) && (kw2 != AZO_KEYWORD_DOUBLE)) return AZO_PARSER_ERROR_SYNTAX;
		end = token->end;
		node = new_named_reference (AZO_TERM_REFERENCE_VARIABLE, start, end, (kw2 == AZO_KEYWORD_FLOAT) ? "complex float" : "complex double");
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	} else {
		node = azo_node_new_reference (AZO_TERM_REFERENCE_VARIABLE, parser->src, token);
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	}
	while (AZO_TOKEN_IS_OPERATOR (token) && (AZO_TOKEN_OPERATOR_CODE (token) == AZO_OPERATOR_DOT)) {
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		if (!AZO_TOKEN_IS_WORD (token)) return AZO_PARSER_ERROR_INVALID_TYPE_EXPRESSION;
		AZONode *member = azo_node_new_reference (AZO_TERM_REFERENCE_MEMBER, parser->src, token);
		end = token->end;
		node = azo_node_new_with_children (AZO_TERM_REFERENCE, AZO_TERM_REFERENCE_PROPERTY, node->term.start, end, 2, node, member);
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	}
	*result = node;
	return AZO_ERROR_NONE;
}

static unsigned int
parse_type_expression (AZOParser *parser, AZOToken *token)
{
	/* Head name path (stops at '<', '[', ',') */
	AZONode *head;
	unsigned int error = parse_type_path (parser, token, &head);
	if (error) return error;
	parser_append (parser, head);
	if (token_is_angle_open (token)) {
		error = parse_generic_arguments (parser, token);
		if (error) return error;
	}
	while (token_is_empty_subscript (parser, token)) {
		error = parse_array_shorthand (parser, token);
		if (error) return error;
	}
	return AZO_ERROR_NONE;
}

/*
 * Lookahead: does a type expression followed by a bareword NAME start here?
 * Disambiguates declarations/typed args (map<string,any> x) from comparison
 * statements (a < b). Read-only - the tokenizer is position-based, so we scan a
 * copy and leave the real token untouched.
 */
static unsigned int
lookahead_type_then_name (AZOParser *parser, AZOToken *token)
{
	AZOToken t = *token;
	if (!AZO_TOKEN_IS_WORD (&t)) return 0;
	unsigned int kw = azo_token_get_keyword (&t, parser->src);
	if ((kw != AZO_KEYWORD_NONE) && !AZO_KEYWORD_IS_PRIMITIVE_TYPE (kw)) return 0;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, &t)) return 0;
	if (kw == AZO_KEYWORD_COMPLEX) {
		/* complex float / complex double are two-word type names */
		unsigned int kw2 = azo_token_get_keyword (&t, parser->src);
		if ((kw2 != AZO_KEYWORD_FLOAT) && (kw2 != AZO_KEYWORD_DOUBLE)) return 0;
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, &t)) return 0;
	}
	while (AZO_TOKEN_IS_OPERATOR (&t) && (AZO_TOKEN_OPERATOR_CODE (&t) == AZO_OPERATOR_DOT)) {
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, &t)) return 0;
		if (!AZO_TOKEN_IS_WORD (&t)) return 0;
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, &t)) return 0;
	}
	if (AZO_TOKEN_IS_OPERATOR (&t) && (AZO_TOKEN_OPERATOR_CODE (&t) == AZO_OPERATOR_LT)) {
		int depth = 1;
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, &t)) return 0;
		while (depth > 0) {
			if (t.type == AZO_TOKEN_EOF) return 0;
			if (AZO_TOKEN_IS_OPERATOR (&t)) {
				unsigned int op = AZO_TOKEN_OPERATOR_CODE (&t);
				if (op == AZO_OPERATOR_LT) depth += 1;
				else if (op == AZO_OPERATOR_GT) depth -= 1;
				else if (op == AZO_OPERATOR_SHIFT_RIGHT) depth -= 2;
				else if (op == AZO_OPERATOR_SHIFT_LEFT) depth += 2;
				else if (op == AZO_OPERATOR_GE) depth -= 1;
				else if (op == AZO_OPERATOR_COMMA) { /* type-argument separator */ }
				else return 0;
			} else if (AZO_TOKEN_IS_WORD (&t) || AZO_TOKEN_IS_NUMBER (&t) || (t.type == AZO_TOKEN_TEXT)) {
				/* type name component */
			} else if ((t.type == AZO_TOKEN_COMMA) || AZO_TOKEN_IS_BRACKET (&t)) {
				/* separator or array suffix */
			} else {
				return 0;
			}
			if (!azo_tokenizer_get_next_token (&parser->tokenizer, &t)) return 0;
		}
	}
	while (t.type == AZO_TOKEN_LEFT_BRACKET) {
		AZOToken n = t;
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, &n)) return 0;
		if (n.type != AZO_TOKEN_RIGHT_BRACKET) return 0;
		/* Skip both '[' and ']' */
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, &t)) return 0;
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, &t)) return 0;
	}
	return AZO_TOKEN_IS_WORD (&t) && (azo_token_get_keyword (&t, parser->src) == AZO_KEYWORD_NONE);
}

/*
 * Parse a single argument definition
 *   Type NAME      (typed)
 *   Type... NAME   (typed variadic - has to be the last argument)
 *   NAME           (untyped)
 *
 * has_type is set to 1 if the argument has an explicit type, 0 otherwise
 * (the typedness is needed by the lambda rule: arguments are either all
 * typed or all untyped, and the return type requires typed arguments)
 */

static unsigned int
parse_argument_definition (AZOParser *parser, AZOToken *token, unsigned int *has_type)
{
	AZONode *left, *right, *decl;
	unsigned int result, start, is_vararg;
	if (token->type == AZO_TOKEN_EOF) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	start = token->start;
	result = parse_type_expression (parser, token);
	if (result) return result;
	if (token->type == AZO_TOKEN_EOF) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* Variadic argument - the ellipsis follows the element type */
	is_vararg = 0;
	if (AZO_TOKEN_IS_OPERATOR (token) && (AZO_TOKEN_OPERATOR_CODE (token) == AZO_OPERATOR_ELLIPSIS)) {
		is_vararg = 1;
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	}
	if ((token->type == AZO_TOKEN_WORD) && (azo_token_get_keyword (token, parser->src) == AZO_KEYWORD_NONE)) {
		AZONode *name = azo_node_new_reference (AZO_TERM_REFERENCE_VARIABLE, parser->src, token);
		parser_append (parser, name);
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		right = parser_detach_last (parser);
		left = parser_detach_last (parser);
		*has_type = 1;
	} else {
		if (is_vararg) {
			/* Varargs need an explicit type (use any... for heterogeneous arguments) */
			right = parser_detach_last (parser);
			azo_node_free_tree (right);
			return AZO_PARSER_ERROR_SYNTAX;
		}
		left = azo_node_new (AZO_TERM_EMPTY, AZO_TERM_GENERIC, start, start);
		right = parser_detach_last (parser);
		*has_type = 0;
	}
	decl = azo_node_new_with_children (AZO_TERM_ARGUMENT_DECLARATION, (is_vararg) ? AZO_TERM_ARGUMENT_DECLARATION_VARARG : AZO_TERM_GENERIC, start, token->start, 2, left, right);
	if (is_vararg && (token->type == AZO_TOKEN_COMMA)) {
		/* A variadic argument has to be the last one */
		azo_node_free_tree (decl);
		return AZO_PARSER_ERROR_SYNTAX;
	}
	parser_append (parser, decl);
	return AZO_ERROR_NONE;
}

/*
 * Parse the remaining argument definitions of an argument list - the first
 * argument is already parsed and appended, token is at the comma or closing
 * parenthesis following it
 *
 * The arguments are appended to the current node (the argument list)
 * any_typed / any_untyped accumulate the typedness of the arguments
 */

static unsigned int
continue_arguments_definition (AZOParser *parser, AZOToken *token, unsigned int *any_typed, unsigned int *any_untyped)
{
	while (token->type == AZO_TOKEN_COMMA) {
		unsigned int is_typed, result;
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		result = parse_argument_definition (parser, token, &is_typed);
		if (result) return result;
		*any_typed |= is_typed;
		*any_untyped |= !is_typed;
	}
	return AZO_ERROR_NONE;
}

/*
 * Lambda:
 *   (ARGUMENTS) => BODY
 *   (ARGUMENTS) RETURN_TYPE => BODY
 *
 * BODY is a block or a single expression (the value is returned implicitly)
 * The return type may only be given if the argument list is empty or all
 * arguments are typed (type_allowed) - for untyped arguments it would be
 * ambiguous with a call of the parenthesized argument
 *
 * Builds an AZO_TERM_FUNCTION node with children [return_type, arguments, body],
 * the same shape the resolver/compiler expect from a function definition
 *
 * The argument list is already parsed and is the last node on the stack
 * Current token is at => or at the return type (only words and void are legal)
 * After completing token points past the body
 */

static unsigned int
parse_lambda (AZOParser *parser, AZOToken *token, unsigned int left_precedence, unsigned int start, unsigned int type_allowed, unsigned int is_static)
{
	AZONode *type, *body;
	unsigned int error;
	/* Optional return type (stops at =>) */
	if (AZO_TOKEN_IS_OPERATOR (token) && (AZO_TOKEN_OPERATOR_CODE (token) == AZO_OPERATOR_LAMBDA)) {
		/* No return type */
		type = azo_node_new (AZO_TERM_EMPTY, AZO_TERM_GENERIC, token->start, token->start);
	} else if (!type_allowed) {
		/* Keep the offending token as anchor for error recovery */
		return AZO_PARSER_ERROR_SYNTAX;
	} else if (azo_token_is_keyword (token, AZO_KEYWORD_VOID, parser->src)) {
		/* void return type */
		type = azo_node_new (AZO_TERM_EMPTY, AZO_TERM_GENERIC, token->start, token->end);
		azo_tokenizer_get_next_token (&parser->tokenizer, token);
	} else if (AZO_TOKEN_IS_WORD (token)) {
		error = parse_type_expression (parser, token);
		if (error) return error;
		type = parser_detach_last (parser);
	} else {
		/* Keep the offending token as anchor for error recovery */
		return AZO_PARSER_ERROR_SYNTAX;
	}
	AZONode *args = parser_detach_last (parser);
	/* The argument list has to fit the run-time signature (a member 'this' is one of the declared arguments) */
	unsigned int n_args = 0;
	for (AZONode *a = args->children; a; a = a->next) n_args += 1;
	if (n_args > AZO_FUNCTION_MAX_ARGS) {
		azo_node_free (type);
		azo_node_free_tree (args);
		return AZO_PARSER_ERROR_TOO_MANY_ARGUMENTS;
	}
	/* => */
	if (!AZO_TOKEN_IS_OPERATOR (token) || (AZO_TOKEN_OPERATOR_CODE (token) != AZO_OPERATOR_LAMBDA)) {
		azo_node_free (type);
		azo_node_free_tree (args);
		/* Keep the offending token as anchor for error recovery */
		return AZO_PARSER_ERROR_SYNTAX;
	}
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) {
		azo_node_free (type);
		azo_node_free_tree (args);
		return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	}
	/* Body: block or a single expression */
	if (token->type == AZO_TOKEN_LEFT_BRACE) {
		error = parse_sentence (parser, token);
	} else {
		/* Expression body - wrap into { return EXPR; } */
		error = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_MINIMUM);
		if (!error) {
			AZONode *expr = parser_detach_last(parser);
			AZONode *ret = azo_node_new_with_children (AZO_TERM_KEYWORD, AZO_KEYWORD_RETURN, expr->term.start, expr->term.end, 1, expr);
			AZONode *block = azo_node_new_with_children (AZO_TERM_BLOCK, AZO_TERM_BLOCK_PLAIN, expr->term.start, expr->term.end, 1, ret);
			parser_append(parser, block);
		}
	}
	if (error) {
		azo_node_free (type);
		azo_node_free_tree (args);
		return error;
	}
	body = parser_detach_last (parser);
	AZONode *expr = azo_node_new_with_children (AZO_TERM_FUNCTION, AZO_TERM_LAMBDA, start, body->term.end, 3, type, args, body);
	expr->type = AZ_TYPE_FUNCTION;
	if (is_static) expr->term.flags = AZO_TERM_FLAG_STATIC;
	parser_append (parser, expr);
	return azo_parser_continue_expression (parser, token, left_precedence);
}

/*
* Parse array element
*   [EXPRESSION]
*
* The empty index ([]) is not supported - array type declarations and new-array
* expressions are a separate construct, not an empty subscript
*
* Current token is at opening bracket
* Array reference is last element in stack
* Result - array element expression as last element in stack
*/

static unsigned int
parse_array_element (AZOParser *parser, AZOToken *token)
{
	AZONode *expr, *left, *right;
	unsigned int error;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	error = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_MINIMUM);
	if (error) return error;
	right = parser_detach_last (parser);
	if (token->type == AZO_TOKEN_EOF) {
		azo_node_free_tree (right);
		return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	}
	if (token->type != AZO_TOKEN_RIGHT_BRACKET) {
		azo_node_free_tree (right);
		return AZO_PARSER_ERROR_SYNTAX;
	}
	azo_tokenizer_get_next_token (&parser->tokenizer, token);
	left = parser_detach_last (parser);
	expr = azo_node_new_with_children (AZO_TERM_ARRAY_ELEMENT, AZO_TERM_GENERIC, left->term.start, right->term.end, 2, left, right);
	parser_append (parser, expr);
	return AZO_ERROR_NONE;
}

/*
* Parse array literal
*   {[EXPRESSION][,EXPRESSION]...}
*
* Current token is at opening brace
*/

static unsigned int
parse_array_literal (AZOParser *parser, AZOToken *token)
{
	unsigned int start = token->start;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;

	/* Empty array: {} */
	if (token->type == AZO_TOKEN_RIGHT_BRACE) {
		AZONode *expr = azo_node_new (AZO_TERM_LITERAL_ARRAY, AZO_TERM_GENERIC, start, token->end);
		expr->type = AZ_TYPE_VALUE_ARRAY;
		parser_append (parser, expr);
		azo_tokenizer_get_next_token (&parser->tokenizer, token);
		return AZO_ERROR_NONE;
	}

	/* Empty map: {:} */
	if (AZO_TOKEN_IS_OPERATOR (token) && (AZO_TOKEN_OPERATOR_CODE (token) == AZO_OPERATOR_COLON)) {
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		if (token->type != AZO_TOKEN_RIGHT_BRACE) return AZO_PARSER_ERROR_SYNTAX;
		AZONode *expr = azo_node_new (AZO_TERM_LITERAL_MAP, AZO_TERM_GENERIC, start, token->end);
		expr->type = AZ_TYPE_MAP;
		parser_append (parser, expr);
		azo_tokenizer_get_next_token (&parser->tokenizer, token);
		return AZO_ERROR_NONE;
	}

	/* Parse the first expression, then decide array vs map by the following token */
	unsigned int error = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_COMMA);
	if (error) return error;
	AZONode *first = parser_detach_last (parser);
	unsigned int is_map = AZO_TOKEN_IS_OPERATOR (token) && (AZO_TOKEN_OPERATOR_CODE (token) == AZO_OPERATOR_COLON);

	AZONode *expr = azo_node_new (is_map ? AZO_TERM_LITERAL_MAP : AZO_TERM_LITERAL_ARRAY, AZO_TERM_GENERIC, start, token->end);
	expr->type = (is_map) ? AZ_TYPE_MAP : AZ_TYPE_VALUE_ARRAY;
	parser_push (parser, expr);
	parser_append (parser, first);

	if (is_map) {
		/* Consume the colon, parse the first value */
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) { error = AZO_PARSER_ERROR_UNEXPECTED_EOF; goto error; }
		error = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_COMMA);
		if (error) goto error;
		/* Remaining entries: , KEY : VALUE */
		while (token->type == AZO_TOKEN_COMMA) {
			if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) { error = AZO_PARSER_ERROR_UNEXPECTED_EOF; goto error; }
			if (token->type == AZO_TOKEN_RIGHT_BRACE) break;
			error = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_COMMA);
			if (error) goto error;
			if (!AZO_TOKEN_IS_OPERATOR (token) || (AZO_TOKEN_OPERATOR_CODE (token) != AZO_OPERATOR_COLON)) { error = AZO_PARSER_ERROR_SYNTAX; goto error; }
			if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) { error = AZO_PARSER_ERROR_UNEXPECTED_EOF; goto error; }
			error = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_COMMA);
			if (error) goto error;
		}
	} else {
		/* Remaining elements: , EXPRESSION */
		while (token->type == AZO_TOKEN_COMMA) {
			if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) { error = AZO_PARSER_ERROR_UNEXPECTED_EOF; goto error; }
			if (token->type == AZO_TOKEN_RIGHT_BRACE) break;
			error = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_COMMA);
			if (error) goto error;
		}
	}

	if (token->type != AZO_TOKEN_RIGHT_BRACE) { error = AZO_PARSER_ERROR_SYNTAX; goto error; }
	expr->term.end = token->end;
	azo_tokenizer_get_next_token (&parser->tokenizer, token);
	parser_pop (parser);
	return AZO_ERROR_NONE;

error:
	parser_pop (parser);
	parser_detach_last (parser);
	azo_node_free_tree (expr);
	return error;
}

/*
* Parse constructor
*   new EXPRESSION(ARGUMENTS)
*
* The class expression is parsed at function precedence: member references bind
* tighter (DOT), so the path is consumed and the parse stops at the constructor's
* opening parenthesis. The rest of the chain (e.g. .someMethod() in
* new MyObject().someMethod()) continues on the NEW node.
*
* Current token is at keyword "new"
* After completing token points past the closing parenthesis
*/

static unsigned int
parse_new (AZOParser *parser, AZOToken *token)
{
	unsigned int start = token->start;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* The class expression (a type expression - generics/arrays resolve here) */
	unsigned int error = parse_type_expression (parser, token);
	if (error) return error;
	/* The constructor arguments */
	if (token->type != AZO_TOKEN_LEFT_PARENTHESIS) return AZO_PARSER_ERROR_SYNTAX;
	error = parse_list (parser, token);
	if (error) return error;
	AZONode *args = parser_detach_last (parser);
	AZONode *type = parser_detach_last (parser);
	AZONode *expr = azo_node_new_with_children (AZO_TERM_KEYWORD, AZO_KEYWORD_NEW, start, args->term.end, 2, type, args);
	parser_append (parser, expr);
	return AZO_ERROR_NONE;
}

/*
 * for (Multi_statement ; [Expression] ; Silent_multi_statement) Sentence
 *
 * Current token is at keyword
 */

static unsigned int
parse_for (AZOParser *parser, AZOToken *token)
{
	unsigned int start = token->start;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* ( */
	if (token->type != AZO_TOKEN_LEFT_PARENTHESIS) return AZO_PARSER_ERROR_SYNTAX;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* Iteration for (type x : expr) is recognized by a declaration whose next
	 * token is ':' - parse the first step statement and look at the terminator */
	unsigned int error = parse_step_statement (parser, token, -1, NULL);
	if (error) return error;
	if (AZO_TOKEN_IS_OPERATOR (token) && (AZO_TOKEN_OPERATOR_CODE (token) == AZO_OPERATOR_COLON)) {
		/* Iteration - the header must be a declaration (for (x : expr) without a
		 * type is not an iteration header) */
		AZONode *decl = parser_peek_last (parser);
		if (!decl || (decl->term.type != AZO_TERM_DECLARATION_LIST)) return AZO_PARSER_ERROR_SYNTAX;
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		error = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_MINIMUM);
		if (error) return error;
		/* ) */
		if (token->type == AZO_TOKEN_EOF) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		if (token->type != AZO_TOKEN_RIGHT_PARENTHESIS) return AZO_PARSER_ERROR_SYNTAX;
		/* Statement/Block */
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		error = parse_sentence (parser, token);
		if (error) return error;
		AZONode *block = parser_detach_last (parser);
		AZONode *iterable = parser_detach_last (parser);
		decl = parser_detach_last (parser);
		AZONode *expr = azo_node_new_with_children (AZO_TERM_KEYWORD, AZO_KEYWORD_FOR, start, block->term.end, 3, decl, iterable, block);
		parser_append (parser, expr);
		return AZO_ERROR_NONE;
	}
	/* Classic for: the first statement is the initialization; handle comma
	 * separated statements and require ';' */
	if (token->type == AZO_TOKEN_COMMA) {
		AZONode *group;
		parser_wrap_last_in_statement_group (parser);
		group = parser->current;
		error = parse_remaining_multi_statement (parser, token, 0);
		if (!error) group->term.end = parser_peek_last (parser)->term.end;
		parser_pop (parser);
		if (error) return error;
	}
	if (token->type != AZO_TOKEN_SEMICOLON) return AZO_PARSER_ERROR_SEMICOLON_MISSING;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* Condition (the ';' was validated above) */
	if (token->type != AZO_TOKEN_SEMICOLON) {
		error = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_MINIMUM);
		if (error) return error;
	} else {
		/* Empty condition */
		AZONode *empty = azo_node_new (AZO_TERM_EMPTY, AZO_TERM_GENERIC, token->start, token->start);
		parser_append (parser, empty);
	}
	/* ; */
	if (token->type == AZO_TOKEN_EOF) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	if (token->type != AZO_TOKEN_SEMICOLON) return AZO_PARSER_ERROR_SYNTAX;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* Step */
	error = parse_multi_statement (parser, token, AZO_TOKEN_RIGHT_PARENTHESIS, 1);
	if (error) return error;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* Statement/Block (the ')' was validated by parse_multi_statement) */
	error = parse_sentence (parser, token);
	if (error) return error;
	AZONode *block = parser_detach_last (parser);
	AZONode *step = parser_detach_last (parser);
	AZONode *cond = parser_detach_last (parser);
	AZONode *init = parser_detach_last (parser);
	AZONode *expr = azo_node_new_with_children (AZO_TERM_KEYWORD, AZO_KEYWORD_FOR, start, block->term.end, 4, init, cond, step, block);
	parser_append (parser, expr);
	return AZO_ERROR_NONE;
}

/*
* while (CONDITION) STATEMENT
*
* Current token is at keyword while
*/

static unsigned int
parse_while (AZOParser *parser, AZOToken *token)
{
	unsigned int start, error;
	/* ( */
	start = token->start;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	if (token->type != AZO_TOKEN_LEFT_PARENTHESIS) return AZO_PARSER_ERROR_SYNTAX;
	/* Expression */
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	error = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_MINIMUM);
	if (error) return error;
	/* ) */
	if (token->type == AZO_TOKEN_EOF) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	if (token->type != AZO_TOKEN_RIGHT_PARENTHESIS) return AZO_PARSER_ERROR_SYNTAX;
	/* Statement/Block */
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	error = parse_sentence (parser, token);
	if (error) return error;
	AZONode *block = parser_detach_last (parser);
	AZONode *cond = parser_detach_last (parser);
	//AZONode *left = azo_node_new (AZO_TERM_EMPTY, AZO_TERM_GENERIC, cond->term.start, cond->term.start);
	//AZONode *right = azo_node_new (AZO_TERM_EMPTY, AZO_TERM_GENERIC, cond->term.start, cond->term.start);
	//AZONode *node = azo_node_new_with_children (AZO_TERM_KEYWORD, AZO_KEYWORD_FOR, start, block->term.end, 4, left, cond, right, block);
	AZONode *node = azo_node_new_with_children (AZO_TERM_KEYWORD, AZO_KEYWORD_WHILE, start, block->term.end, 2, cond, block);
	parser_append (parser, node);
	return AZO_ERROR_NONE;
}

/*
 * do Sentence while (Expression) ;
 *
 * Condition is checked after the statement, so unlike while this cannot
 * be translated into a for node
 *
 * Current token is at keyword do
 */

static unsigned int
parse_do (AZOParser *parser, AZOToken *token)
{
	unsigned int start = token->start;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* Statement/Block */
	unsigned int error = parse_sentence (parser, token);
	if (error) return error;
	AZONode *block = parser_detach_last (parser);
	/* while */
	if (!azo_token_is_keyword (token, AZO_KEYWORD_WHILE, parser->src)) return AZO_PARSER_ERROR_SYNTAX;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* ( */
	if (token->type != AZO_TOKEN_LEFT_PARENTHESIS) return AZO_PARSER_ERROR_SYNTAX;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* Expression */
	error = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_MINIMUM);
	if (error) return error;
	AZONode *cond = parser_detach_last (parser);
	/* ) */
	if (token->type == AZO_TOKEN_EOF) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	if (token->type != AZO_TOKEN_RIGHT_PARENTHESIS) return AZO_PARSER_ERROR_CLOSING_PARENTHESIS_MISSING;
	unsigned int end = token->end;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* ; */
	if (token->type != AZO_TOKEN_SEMICOLON) {
		/* Repair missing semicolon if the next token clearly starts a new sentence */
		/* An identifier also qualifies - nothing can follow the closing parenthesis of do...while */
		if ((token->type != AZO_TOKEN_WORD) && !token_is_sentence_boundary (parser, token)) return AZO_PARSER_ERROR_SEMICOLON_MISSING;
		parser_report_error (parser, token, AZO_PARSER_ERROR_SEMICOLON_MISSING);
	} else {
		end = token->end;
		azo_tokenizer_get_next_token (&parser->tokenizer, token);
	}
	/* Unlike 'for' the condition is evaluated after the block */
	AZONode *expr = azo_node_new_with_children (AZO_TERM_KEYWORD, AZO_KEYWORD_DO, start, end, 2, block, cond);
	parser_append (parser, expr);
	return AZO_ERROR_NONE;
}

/*
* if (EXPRESSION) STATEMENT [ ELSE STATEMENT ]
*
* Current token is at keyword
*/

static unsigned int
parse_if (AZOParser *parser, AZOToken *token)
{
	unsigned int start = token->start;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* ( */
	if (token->type != AZO_TOKEN_LEFT_PARENTHESIS) return AZO_PARSER_ERROR_SYNTAX;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* Expression */
	unsigned int error = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_MINIMUM);
	if (error) return error;
	AZONode *cond = parser_detach_last (parser);
	/* ) */
	if (token->type == AZO_TOKEN_EOF) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	if (token->type != AZO_TOKEN_RIGHT_PARENTHESIS) return AZO_PARSER_ERROR_CLOSING_PARENTHESIS_MISSING;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* Statement/Block */
	error = parse_sentence (parser, token);
	if (error) return error;
	AZONode *if_true = parser_detach_last (parser);
	unsigned int end = if_true->term.end;
	/* Potential else */
	AZONode *if_false = NULL;
	if (azo_token_is_keyword (token, AZO_KEYWORD_ELSE, parser->src)) {
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		/* Statement/Block */
		error = parse_sentence (parser, token);
		if (error) return error;
		if_false = parser_detach_last (parser);
		end = if_false->term.end;
	}
	AZONode *expr = azo_node_new_with_children (AZO_TERM_KEYWORD, AZO_KEYWORD_IF, start, end, 3, cond, if_true, if_false);
	parser_append (parser, expr);
	return AZO_ERROR_NONE;
}

/*
 * Try_statement:
 *   try Protected_block Catch_clause [Catch_clause ...]
 *
 * Protected_block:
 *   Qualified_block
 *   Block
 *
 * Token is at 'try'.
 * KEYWORD(TRY): BLOCK, CATCH, [CATCH ...]
 */

static unsigned int
parse_try (AZOParser *parser, AZOToken *token)
{
	unsigned int start = token->start;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* Protected block (qualified block - same qualifiers as a sentence-level block) */
	int quals = 0;
	unsigned int result = parse_qualifiers (parser, token, &quals);
	if (result) return result;
	if (token->type == AZO_TOKEN_EOF) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	if (token->type != AZO_TOKEN_LEFT_BRACE) return AZO_PARSER_ERROR_SYNTAX;
	if (quals & ~(AZO_TERM_FLAG_STATIC | AZO_TERM_FLAG_MODE_MASK)) return AZO_PARSER_ERROR_SYNTAX;
	result = parse_block (parser, token, AZO_TERM_BLOCK_PLAIN, quals);
	if (result) return result;
	AZONode *body = parser_detach_last (parser);
	AZONode *expr = azo_node_new_with_children (AZO_TERM_KEYWORD, AZO_KEYWORD_TRY, start, body->term.end, 1, body);
	parser_push (parser, expr);
	/* Catch clauses (at least one is required) */
	while (azo_token_is_keyword (token, AZO_KEYWORD_CATCH, parser->src)) {
		result = parse_catch_clause (parser, token);
		if (result) break;
	}
	if (!result && expr->children->next) expr->term.end = parser_peek_last (parser)->term.end;
	parser_pop (parser);
	if (!result && !expr->children->next) result = AZO_PARSER_ERROR_SYNTAX;
	return result;
}

/*
 * Catch_clause:
 *   catch (NAME [: NAME [, NAME ...]]) Protected_block
 *
 * Token is at 'catch'.
 * CATCH: REFERENCE_VARIABLE (binding), LIST [REFERENCE ...] (filters, empty = catch-all), BLOCK
 */

static unsigned int
parse_catch_clause (AZOParser *parser, AZOToken *token)
{
	unsigned int start = token->start;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* ( */
	if (token->type != AZO_TOKEN_LEFT_PARENTHESIS) return AZO_PARSER_ERROR_SYNTAX;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* Binding name */
	if (!azo_token_is_bareword(token, parser->src)) return AZO_PARSER_ERROR_SYNTAX;
	AZONode *binding = azo_node_new_reference (AZO_TERM_REFERENCE_VARIABLE, parser->src, token);
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) {
		azo_node_free_tree (binding);
		return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	}
	/* Optional filter list : NAME [, NAME ...] */
	AZONode *filters = azo_node_new (AZO_TERM_LIST, AZO_TERM_GENERIC, token->start, token->start);
	AZONode *tail = NULL;
	unsigned int result = AZO_ERROR_NONE;
	if (AZO_TOKEN_IS_OPERATOR (token) && (AZO_TOKEN_OPERATOR_CODE (token) == AZO_OPERATOR_COLON)) {
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) {
			azo_node_free_tree (filters);
			azo_node_free_tree (binding);
			return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		}
		filters->term.start = token->start;
		while (1) {
			if (!azo_token_is_bareword(token, parser->src)) {
				result = AZO_PARSER_ERROR_SYNTAX;
				break;
			}
			AZONode *filter = azo_node_new_reference (AZO_TERM_REFERENCE_VARIABLE, parser->src, token);
			filter->parent = filters;
			if (tail) {
				tail->next = filter;
			} else {
				filters->children = filter;
			}
			tail = filter;
			if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) {
				result = AZO_PARSER_ERROR_UNEXPECTED_EOF;
				break;
			}
			if (!AZO_TOKEN_IS_OPERATOR (token) || (AZO_TOKEN_OPERATOR_CODE (token) != AZO_OPERATOR_COMMA)) break;
			if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) {
				result = AZO_PARSER_ERROR_UNEXPECTED_EOF;
				break;
			}
		}
		filters->term.end = tail->term.end;
	}
	/* ) */
	if (!result && (token->type == AZO_TOKEN_EOF)) {
		result = AZO_PARSER_ERROR_UNEXPECTED_EOF;
	}
	if (!result && (token->type != AZO_TOKEN_RIGHT_PARENTHESIS)) {
		result = AZO_PARSER_ERROR_CLOSING_PARENTHESIS_MISSING;
	}
	if (!result && !azo_tokenizer_get_next_token (&parser->tokenizer, token)) {
		result = AZO_PARSER_ERROR_UNEXPECTED_EOF;
	}
	/* Protected block */
	int quals = 0;
	if (!result) {
		result = parse_qualifiers (parser, token, &quals);
		if (token->type == AZO_TOKEN_EOF) {
			result = AZO_PARSER_ERROR_UNEXPECTED_EOF;
		}
		if (quals & ~(AZO_TERM_FLAG_STATIC | AZO_TERM_FLAG_MODE_MASK)) {
			result = AZO_PARSER_ERROR_SYNTAX;
		}
	}
	if (!result && (token->type != AZO_TOKEN_LEFT_BRACE)) {
		return AZO_PARSER_ERROR_SYNTAX;
	}
	if (result) {
		azo_node_free_tree (filters);
		azo_node_free_tree (binding);
		return result;
	}
	AZONode *clause = azo_node_new_with_children (AZO_TERM_CATCH, AZO_TERM_GENERIC, start, token->end, 2, binding, filters);
	parser_push (parser, clause);
	result = parse_block (parser, token, AZO_TERM_BLOCK_PLAIN, quals);
	parser_pop (parser);
	if (!result) clause->term.end = parser_peek_last (parser)->term.end;
	return result;
}

/*
 * Throw_statement:
 *   throw Expression
 *
 * Token is at 'throw'.
 * KEYWORD(THROW): EXPRESSION
 */

static unsigned int
parse_throw (AZOParser *parser, AZOToken *token)
{
	unsigned int start = token->start;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* throw requires an exception expression (rethrow is throw e;) */
	if ((token->type == AZO_TOKEN_SEMICOLON) || (token->type == AZO_TOKEN_RIGHT_BRACE) || (token->type == AZO_TOKEN_EOF)) return AZO_PARSER_ERROR_SYNTAX;
	unsigned int result = azo_parser_parse_expression (parser, token, AZO_PRECEDENCE_MINIMUM);
	if (result) return result;
	AZONode *val = parser_detach_last (parser);
	AZONode *expr = azo_node_new_with_children (AZO_TERM_KEYWORD, AZO_KEYWORD_THROW, start, val->term.end, 1, val);
	parser_append (parser, expr);
	return AZO_ERROR_NONE;
}

/*
 * Exception_declaration (compile-time directive):
 *   exception NAME
 *   exception NAME : NAME [, NAME ...]
 *
 * Token is at 'exception'. The terminating ';' is captured by parse_line.
 * KEYWORD(EXCEPTION): REFERENCE(name), [REFERENCE(category) ...]
 * One child = category declaration, more = type declaration in categories.
 */

static unsigned int
parse_exception_declaration (AZOParser *parser, AZOToken *token)
{
	unsigned int start = token->start;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	/* Declared name */
	if (!azo_token_is_bareword(token, parser->src)) return AZO_PARSER_ERROR_SYNTAX;
	AZONode *name = azo_node_new_reference (AZO_TERM_REFERENCE_VARIABLE, parser->src, token);
	AZONode *expr = azo_node_new_with_children (AZO_TERM_KEYWORD, AZO_KEYWORD_EXCEPTION, start, name->term.end, 1, name);
	AZONode *tail = name;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) {
		azo_node_free_tree (expr);
		return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	}
	/* Optional category list : NAME [, NAME ...] */
	if (AZO_TOKEN_IS_OPERATOR (token) && (AZO_TOKEN_OPERATOR_CODE (token) == AZO_OPERATOR_COLON)) {
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) {
			azo_node_free_tree (expr);
			return AZO_PARSER_ERROR_UNEXPECTED_EOF;
		}
		while (1) {
			if (!azo_token_is_bareword(token, parser->src)) {
				azo_node_free_tree (expr);
				return AZO_PARSER_ERROR_SYNTAX;
			}
			AZONode *category = azo_node_new_reference (AZO_TERM_REFERENCE_VARIABLE, parser->src, token);
			category->parent = expr;
			tail->next = category;
			tail = category;
			expr->term.end = category->term.end;
			if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) {
				azo_node_free_tree (expr);
				return AZO_PARSER_ERROR_UNEXPECTED_EOF;
			}
			if (!AZO_TOKEN_IS_OPERATOR (token) || (AZO_TOKEN_OPERATOR_CODE (token) != AZO_OPERATOR_COMMA)) break;
			if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) {
				azo_node_free_tree (expr);
				return AZO_PARSER_ERROR_UNEXPECTED_EOF;
			}
		}
	}
	parser_append (parser, expr);
	return AZO_ERROR_NONE;
}

#ifdef HAS_DEBUG_KEYWORD

static int
parse_debug(AZOParser *parser, AZOToken *token)
{
	AZString *text = NULL;
	unsigned int flags = 0;
	unsigned int start = token->start;
	if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	while((token->type != AZO_TOKEN_SEMICOLON) && (token->type != AZO_TOKEN_RIGHT_BRACE)) {
		if (token->type == AZO_TOKEN_TEXT) {
			text = az_string_new_length (parser->src->cdata + token->start + 1, token->end - token->start - 2);
		} else if (token->type == AZO_TOKEN_WORD) {
			if (azo_token_equals_str(token, (const uint8_t *) "resolver_tree", parser->src->cdata)) {
				flags |= AZO_TERM_DEBUG_RESOLVER_TREE;
			} else if (azo_token_equals_str(token, (const uint8_t *) "optimizer_tree", parser->src->cdata)) {
				flags |= AZO_TERM_DEBUG_OPTIMIZER_TREE;
			} else if (azo_token_equals_str(token, (const uint8_t *) "interpreter_stack", parser->src->cdata)) {
				flags |= AZO_TERM_DEBUG_INTERPRETER_STACK;
			}
		}
		if (!azo_tokenizer_get_next_token (&parser->tokenizer, token)) return AZO_PARSER_ERROR_UNEXPECTED_EOF;
	}
	AZONode *debug = azo_node_new(AZO_TERM_KEYWORD, AZO_KEYWORD_DEBUG, start, token->end);
	debug->term.flags = flags;
	if (text) az_packed_value_set_string(&debug->value, text);
	parser_append (parser, debug);
	return AZO_ERROR_NONE;
}
#endif

/*
 * Consume token and go forward if it is given keyword
 */

static int
parse_keyword(AZOParser *parser, AZOToken *token, unsigned int keyword)
{
	if (azo_token_get_keyword(token, parser->src) == keyword) {
		azo_tokenizer_get_next_token (&parser->tokenizer, token);
		return 1;
	}
	return 0;
}

/*
 * Parse qualifiers
 *
 * The order is fixed:
 * [static | shared] [final] [weak] [const]
 */

static int
parse_qualifiers(AZOParser *parser, AZOToken *token, int *quals)
{
	if (parse_keyword(parser, token, AZO_KEYWORD_STATIC)) *quals |= AZO_TERM_FLAG_STATIC;
	if (parse_keyword(parser, token, AZO_KEYWORD_SHARED)) {
		if (*quals & AZO_TERM_FLAG_STATIC) return AZO_PARSER_ERROR_SYNTAX;
		*quals |= AZO_TERM_FLAG_SHARED;
	}
	if (parse_keyword(parser, token, AZO_KEYWORD_FINAL)) *quals |= AZO_TERM_FLAG_FINAL;
	if (parse_keyword(parser, token, AZO_KEYWORD_WEAK)) *quals |= AZO_TERM_FLAG_WEAK;
	if (parse_keyword(parser, token, AZO_KEYWORD_CONST)) *quals |= AZO_TERM_FLAG_CONST;
	/* Computation modes (valid as block qualifiers; non-block use sites reject them) */
	if (parse_keyword(parser, token, AZO_KEYWORD_FINITE)) *quals |= AZO_TERM_FLAG_FINITE;
	if (parse_keyword(parser, token, AZO_KEYWORD_SATURATE)) {
		/* saturate and wrap set the same integer-mode knob - combining them is always a typo */
		if (*quals & AZO_TERM_FLAG_WRAP) return AZO_PARSER_ERROR_SYNTAX;
		*quals |= AZO_TERM_FLAG_SATURATE;
	}
	if (parse_keyword(parser, token, AZO_KEYWORD_WRAP)) {
		if (*quals & AZO_TERM_FLAG_SATURATE) return AZO_PARSER_ERROR_SYNTAX;
		*quals |= AZO_TERM_FLAG_WRAP;
	}
	if ((*quals & AZO_TERM_FLAG_WEAK) && !(*quals & (AZO_TERM_FLAG_STATIC | AZO_TERM_FLAG_SHARED))) return AZO_PARSER_ERROR_WEAK_NOT_STATIC;
	return 0;
}
