/* Parser tests */

#include <string.h>

#include <az/az.h>
#include <az/object.h>
#include <azo/source.h>
#include <azo/parser.h>
#include <azo/node.h>
#include <azo/keyword.h>
#include <azo/operator.h>
#include <azo/errors.h>

#include "unity/unity.h"
#include "test.h"

AZONode *
parse_text(const char *text, AZOParser *parser, AZOSource **src)
{
    *src = azo_source_new_static((const uint8_t *) "test", (const uint8_t *) text, strlen(text));
    azo_parser_setup(parser, *src);
    return azo_parser_parse(parser);
}

void
free_parse(AZOParser *parser, AZOSource *src, AZONode *tree)
{
    if (tree) azo_node_free_tree(tree);
    azo_parser_release(parser);
    az_object_unref((AZObject *) src);
}

void
test_parser(void)
{
    az_init();
    /* Flatten simple assignment tree */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("a = 1;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(4, n);
        /* PROGRAM -> ASSIGN(=) -> REFERENCE(a), CONSTANT(1) */
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN_PLAIN, nodes[1]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_CONSTANT, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_INT32(1, nodes[3]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Syntax error is logged into the error list */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("a = ;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_INVALID_START_OF_EXPRESSION, parser.errors[0].code);
        TEST_ASSERT_EQUAL_STRING(azo_get_error_str(AZO_PARSER_ERROR_INVALID_START_OF_EXPRESSION), parser.errors[0].message);
        TEST_ASSERT_EQUAL_STRING("Unknown error", azo_get_error_str(999));
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Function argument lists are limited to AZO_FUNCTION_MAX_ARGS (32 signature slots) */
    {
        static char text[4096];
        char params[2048], call_args[2048];
        params[0] = 0;
        call_args[0] = 0;
        for (int i = 0; i < 32; i++) {
            sprintf(params + strlen(params), "%sint32 a%d", (i) ? ", " : "", i);
            sprintf(call_args + strlen(call_args), "%s%d", (i) ? ", " : "", i + 1);
        }
        AZOParser parser;
        AZOSource *src;
        AZONode *tree;
        /* 32 lambda arguments parse */
        sprintf(text, "f = (%s) int32 => { return a31; };", params);
        tree = parse_text(text, &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
        /* 33 lambda arguments are a parse error */
        sprintf(text, "f = (%s, int32 a32) int32 => { return a32; };", params);
        tree = parse_text(text, &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_GREATER_OR_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_TOO_MANY_ARGUMENTS, parser.errors[0].code);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
        /* 32 call arguments parse */
        sprintf(text, "f(%s);", call_args);
        tree = parse_text(text, &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
        /* 33 call arguments are a parse error */
        sprintf(text, "f(%s, 33);", call_args);
        tree = parse_text(text, &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_GREATER_OR_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_TOO_MANY_ARGUMENTS, parser.errors[0].code);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Recovery: garbage sentence is replaced by INVALID node, parsing continues */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("{ %%%; b = 2; }", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> BLOCK -> INVALID, ASSIGN(b = 2) */
        TEST_ASSERT_EQUAL_UINT(6, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_INVALID, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_CONSTANT, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_INT32(2, nodes[5]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_INVALID_START_OF_EXPRESSION, parser.errors[0].code);
        free_parse(&parser, src, tree);
    }
    /* Recovery at top level: poison node replaces the garbage, next line parses */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("a = ; b = 2;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> INVALID(a = ...), ASSIGN(b = 2) */
        TEST_ASSERT_EQUAL_UINT(5, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_INVALID, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_CONSTANT, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_INT32(2, nodes[4]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Missing semicolon before } is repaired without consuming the brace */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("{ a = 1 }", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> BLOCK -> ASSIGN(a = 1) - no poison node */
        TEST_ASSERT_EQUAL_UINT(5, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_CONSTANT, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_INT32(1, nodes[4]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SEMICOLON_MISSING, parser.errors[0].code);
        free_parse(&parser, src, tree);
    }
    /* Missing semicolon before else is repaired, if-else parses completely */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("if (a) b = 1 else b = 2;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> IF(a, ASSIGN(b = 1), ASSIGN(b = 2)) */
        TEST_ASSERT_EQUAL_UINT(9, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_IF, nodes[1]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_INT32(1, nodes[5]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[6]->term.type);
        TEST_ASSERT_EQUAL_INT32(2, nodes[8]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SEMICOLON_MISSING, parser.errors[0].code);
        free_parse(&parser, src, tree);
    }
    /* Single block is sentence */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("{ a = 1; }", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Block node span covers the braces */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("x = 0; { a = 1; } y = 2;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, nodes[4]->term.type);
        /* { is at offset 7, } ends at offset 17 */
        TEST_ASSERT_EQUAL_UINT(7, nodes[4]->term.start);
        TEST_ASSERT_EQUAL_UINT(17, nodes[4]->term.end);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* do STATEMENT while (EXPRESSION) ; */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("do a = a + 1; while (a < 100);", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> DO(ASSIGN(a = a + 1), COMPARISON(a < 100)) */
        TEST_ASSERT_EQUAL_UINT(10, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_DO, nodes[1]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BINARY, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ARITHMETIC_PLUS, nodes[4]->term.subtype);
        TEST_ASSERT_EQUAL_INT32(1, nodes[6]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_COMPARISON, nodes[7]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_COMPARISON_LT, nodes[7]->term.subtype);
        TEST_ASSERT_EQUAL_INT32(100, nodes[9]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* do-while requires semicolon, missing one is repaired */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("do a = 1; while (a < 2) b = 3;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> DO(...), ASSIGN(b = 3) */
        TEST_ASSERT_EQUAL_UINT(11, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_DO, nodes[1]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[8]->term.type);
        TEST_ASSERT_EQUAL_INT32(3, nodes[10]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SEMICOLON_MISSING, parser.errors[0].code);
        free_parse(&parser, src, tree);
    }
    /* Parsing aborts when the error list is full */
    {
        AZOParser parser;
        AZOSource *src;
        /* 30 garbage sentences, error list caps at AZO_PARSER_MAX_ERRORS */
        AZONode *tree = parse_text("%;%;%;%;%;%;%;%;%;%;%;%;%;%;%;%;%;%;%;%;%;%;%;%;%;%;%;%;%;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_MAX_ERRORS, parser.n_errors);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Multi_statement: comma-separated assignments in one line */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("a = 1, b = 2;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> STATEMENT_GROUP(ASSIGN(a = 1), ASSIGN(b = 2)) */
        TEST_ASSERT_EQUAL_UINT(8, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_STATEMENT_GROUP, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_INT32(1, nodes[4]->value.v.int32_v);
        TEST_ASSERT_EQUAL_INT32(2, nodes[7]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Multi_statement: declaration with its own comma list is not split */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("int32 a = 1, b = 2;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> DECLARATION_LIST(int32, DECL(a = 1), DECL(b = 2)) */
        TEST_ASSERT_EQUAL_UINT(9, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION_LIST, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION, nodes[6]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Multi_statement: return cannot be an item */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("return 1, 2;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Multi_statement: items cannot be empty */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("a = 1, ;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Multi_statement: missing semicolon after the last item is repaired */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("a = 1, b = 2", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(8, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_STATEMENT_GROUP, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SEMICOLON_MISSING, parser.errors[0].code);
        free_parse(&parser, src, tree);
    }
    /* For: multi-statements in the header are collected under statement groups */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("for (i = 0, j = 1; i < 3; i++, j--) b = 2;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[32];
        unsigned int n = azo_node_flatten(tree, nodes, 32);
        /* PROGRAM -> FOR(STATEMENT_GROUP(init...), COMPARISON, STATEMENT_GROUP(step...), ASSIGN) */
        TEST_ASSERT_EQUAL_UINT(20, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_FOR, nodes[1]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_STATEMENT_GROUP, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[6]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_COMPARISON, nodes[9]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_STATEMENT_GROUP, nodes[12]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_SUFFIX, nodes[13]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_SUFFIX, nodes[15]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[17]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* For: single header statements are not wrapped */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("for (i = 0; i < 3; i++) b = 2;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[32];
        unsigned int n = azo_node_flatten(tree, nodes, 32);
        TEST_ASSERT_EQUAL_UINT(13, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_FOR, nodes[1]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_COMPARISON, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_SUFFIX, nodes[8]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[10]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* For: condition may be omitted */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("for (i = 0;; i++) b = 2;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(11, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_FOR, nodes[1]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_EMPTY, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_SUFFIX, nodes[6]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* break and continue are simple keyword statements */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("while (a) { break; continue; }", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> FOR(EMPTY, a, EMPTY, BLOCK(BREAK, CONTINUE)) */
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_WHILE, nodes[1]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_BREAK, nodes[4]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_CONTINUE, nodes[5]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* break without semicolon at EOF is repaired */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("while (a) break", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_BREAK, nodes[3]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SEMICOLON_MISSING, parser.errors[0].code);
        free_parse(&parser, src, tree);
    }
    /* debug is not part of the language spec (HAS_DEBUG_KEYWORD not defined) */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("debug;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
#ifdef HAS_DEBUG_KEYWORD
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
#else
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
#endif
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* return with and without a value */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("return 1; return;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> RETURN(1), RETURN(no children) */
        TEST_ASSERT_EQUAL_UINT(4, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_RETURN, nodes[1]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_CONSTANT, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_INT32(1, nodes[2]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_RETURN, nodes[3]->term.subtype);
        TEST_ASSERT_NULL(nodes[3]->children);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* bare return before } gets the missing semicolon repaired */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("{ return }", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(3, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_RETURN, nodes[2]->term.subtype);
        TEST_ASSERT_NULL(nodes[2]->children);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SEMICOLON_MISSING, parser.errors[0].code);
        free_parse(&parser, src, tree);
    }
    /* bare return at EOF is repaired */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("return", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(2, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_RETURN, nodes[1]->term.subtype);
        TEST_ASSERT_NULL(nodes[1]->children);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SEMICOLON_MISSING, parser.errors[0].code);
        free_parse(&parser, src, tree);
    }
    /* Qualifiers must be in order order (compiler ignores them, parser keeps them) */
    {
        const char *srcs[] = {
            "static final weak const int32 a = 1;",
            "static final const int32 a = 1;",
            "static const int32 a = 1;",
            "static int32 a = 1;",
            "const int32 a = 1;",
            NULL
        };
        for (int i = 0; srcs[i]; i++) {
            AZOParser parser;
            AZOSource *src;
            AZONode *tree = parse_text(srcs[i], &parser, &src);
            TEST_ASSERT_NOT_NULL(tree);
            AZONode *nodes[16];
            unsigned int n = azo_node_flatten(tree, nodes, 16);
            /* PROGRAM -> DECLARATION_LIST(int32, DECL(a = 1)) */
            TEST_ASSERT_EQUAL_UINT(6, n);
            TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION_LIST, nodes[1]->term.type);
            TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION, nodes[3]->term.type);
            TEST_ASSERT_EQUAL_INT32(1, nodes[5]->value.v.int32_v);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(0, parser.n_errors, srcs[i]);
            free_parse(&parser, src, tree);
        }
    }
    /* Each qualifier only once per declaration */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("static static int32 a = 1;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SYNTAX, parser.errors[0].code);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* No static and shared simultaneously */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("static shared int32 a = 1;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SYNTAX, parser.errors[0].code);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Qualified empty statement is an error */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("static;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* 'function' as a type in declaration */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("function f;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> DECLARATION_LIST(function, DECL(f)) */
        TEST_ASSERT_EQUAL_UINT(5, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION_LIST, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Keyword cannot be used as a variable name in a declaration list */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("int32 a, if = 1;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* for with all clauses empty */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("for (;;) b = 1;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> FOR(EMPTY, EMPTY, EMPTY, ASSIGN(b = 1)) */
        TEST_ASSERT_EQUAL_UINT(8, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_FOR, nodes[1]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_EMPTY, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_EMPTY, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_EMPTY, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* 'function' as a type, initialized with a lambda */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("function f = () void => { return; };", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> DECL_LIST(function, DECL(f, FUNCTION_STATIC(void, (), { return; }))) */
        TEST_ASSERT_EQUAL_UINT(10, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION_LIST, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FUNCTION, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LAMBDA, nodes[5]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_EMPTY, nodes[6]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LIST, nodes[7]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, nodes[8]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[9]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_RETURN, nodes[9]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Lambda: untyped args, expression body */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("f = (a, b) => a + b;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[24];
        unsigned int n = azo_node_flatten(tree, nodes, 24);
        /* PROGRAM -> ASSIGN(f, FUNCTION_STATIC(EMPTY, LIST(a, b), return +(a, b))) */
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FUNCTION, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LAMBDA, nodes[3]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_EMPTY, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LIST, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ARGUMENT_DECLARATION, nodes[6]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[13]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_RETURN, nodes[13]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BINARY, nodes[14]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ARITHMETIC_PLUS, nodes[14]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Lambda: typed args + return type + block body */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("f = (int32 a, int32 b) int32 => { return a + b; };", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[24];
        unsigned int n = azo_node_flatten(tree, nodes, 24);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FUNCTION, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LAMBDA, nodes[3]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LIST, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ARGUMENT_DECLARATION, nodes[6]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, nodes[12]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Lambda: empty args */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("f = () => 42;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FUNCTION, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LAMBDA, nodes[3]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[7]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_RETURN, nodes[7]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_CONSTANT, nodes[8]->term.type);
        TEST_ASSERT_EQUAL_INT32(42, nodes[8]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Lambda: variadic argument */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("f = (string a, float... args) => a;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[24];
        unsigned int n = azo_node_flatten(tree, nodes, 24);
        /* PROGRAM -> ASSIGN(f, FUNCTION(EMPTY, LIST(DECL(string a), DECL_VARARG(float... args)), return a)) */
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FUNCTION, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LAMBDA, nodes[3]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LIST, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ARGUMENT_DECLARATION, nodes[6]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_GENERIC, nodes[6]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ARGUMENT_DECLARATION, nodes[9]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ARGUMENT_DECLARATION_VARARG, nodes[9]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Lambda: variadic argument with 'any' element type */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("f = (any... args) => args;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ARGUMENT_DECLARATION, nodes[6]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ARGUMENT_DECLARATION_VARARG, nodes[6]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Lambda: untyped variadic argument is an error */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("f = (args...) => args;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT(parser.n_errors >= 1);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SYNTAX, parser.errors[0].code);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Lambda: variadic argument has to be the last one */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("f = (float... args, int32 a) => a;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT(parser.n_errors >= 1);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SYNTAX, parser.errors[0].code);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Lambda: variadic first argument followed by another is an error */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("f = (float... a, float... b) => a;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT(parser.n_errors >= 1);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SYNTAX, parser.errors[0].code);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Lambda: empty args with return type */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("f = () int32 => 42;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FUNCTION, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LAMBDA, nodes[3]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LIST, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[7]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_RETURN, nodes[7]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_CONSTANT, nodes[8]->term.type);
        TEST_ASSERT_EQUAL_INT32(42, nodes[8]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Lambda: empty args with void return type */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("f = () void => { return; };", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FUNCTION, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_EMPTY, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LIST, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, nodes[6]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Lambda: typed args, member reference return type */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("f = (int32 x) mod.Type => x;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* The tree must contain a FUNCTION whose return type is a member reference (mod.Type) */
        unsigned int seen_function = 0, seen_property_type = 0;
        for (unsigned int i = 0; i < n; i++) {
            if (nodes[i]->term.type == AZO_TERM_FUNCTION) {
                seen_function = 1;
                AZONode *type = nodes[i]->children;
                if (type && (type->term.type == AZO_TERM_REFERENCE) && (type->term.subtype == AZO_TERM_REFERENCE_PROPERTY)) seen_property_type = 1;
            }
        }
        TEST_ASSERT(seen_function);
        TEST_ASSERT(seen_property_type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Lambda: static context */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("f = static () int32 => { return 42; };", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FUNCTION, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LIST, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, nodes[6]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Type expressions: only NAME[.NAME...] is allowed (language.txt: Type_expression) */
    {
        const char *srcs[] = {
            /* function call as lambda return type */
            "f = (int32 x) factory() => x;",
            /* function call as declaration type */
            "factory() x = 1;",
            /* array reference as declaration type */
            "arr[0] x = 1;",
            NULL
        };
        for (int i = 0; srcs[i]; i++) {
            AZOParser parser;
            AZOSource *src;
            AZONode *tree = parse_text(srcs[i], &parser, &src);
            if (tree) azo_node_free_tree(tree);
            TEST_ASSERT_GREATER_THAN_UINT_MESSAGE(0, parser.n_errors, srcs[i]);
            azo_parser_release(&parser);
            az_object_unref((AZObject *) src);
        }
    }
    /* Declaration: member-qualified type name */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("Widgets.Button b = null;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION_LIST, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE_PROPERTY, nodes[2]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Lambda: return type requires typed arguments */
    {
        const char *srcs[] = {
            "f = (x) int32 => x;",
            "f = (x) void => x;",
            "f = (a, b) int32 => a;",
            "f = (x) mod.Type => x;",
            NULL
        };
        for (int i = 0; srcs[i]; i++) {
            AZOParser parser;
            AZOSource *src;
            AZONode *tree = parse_text(srcs[i], &parser, &src);
            if (tree) azo_node_free_tree(tree);
            TEST_ASSERT_GREATER_THAN_UINT_MESSAGE(0, parser.n_errors, srcs[i]);
            azo_parser_release(&parser);
            az_object_unref((AZObject *) src);
        }
    }
    /* Lambda: arguments are either all typed or all untyped */
    {
        const char *srcs[] = {
            "f = (int32 a, b) => a;",
            "f = (a, int32 b) => a;",
            "f = (int32 a, b) int32 => a;",
            NULL
        };
        for (int i = 0; srcs[i]; i++) {
            AZOParser parser;
            AZOSource *src;
            AZONode *tree = parse_text(srcs[i], &parser, &src);
            if (tree) azo_node_free_tree(tree);
            TEST_ASSERT_GREATER_THAN_UINT_MESSAGE(0, parser.n_errors, srcs[i]);
            azo_parser_release(&parser);
            az_object_unref((AZObject *) src);
        }
    }
    /* Lambda: nested lambda as body */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("f = (a) => (b) => a + b;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        AZONode *nodes[32];
        unsigned int n = azo_node_flatten(tree, nodes, 32);
        unsigned int n_lambdas = 0;
        for (unsigned int i = 0; i < n; i++) if (nodes[i]->term.type == AZO_TERM_FUNCTION) n_lambdas += 1;
        TEST_ASSERT_EQUAL_UINT(2, n_lambdas);
        free_parse(&parser, src, tree);
    }
    /* Cast of a member of a lambda (the motivating example) */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("v = (int32) (int32 x) int32 => { return -x; }.numArgs;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        AZONode *nodes[32];
        unsigned int n = azo_node_flatten(tree, nodes, 32);
        unsigned int has_cast = 0, has_lambda = 0, has_member = 0;
        for (unsigned int i = 0; i < n; i++) {
            if (nodes[i]->term.type == AZO_TERM_CAST) has_cast = 1;
            if (nodes[i]->term.type == AZO_TERM_FUNCTION) has_lambda = 1;
            if ((nodes[i]->term.type == AZO_TERM_REFERENCE) && (nodes[i]->term.subtype == AZO_TERM_REFERENCE_PROPERTY)) has_member = 1;
        }
        TEST_ASSERT_TRUE(has_cast);
        TEST_ASSERT_TRUE(has_lambda);
        TEST_ASSERT_TRUE(has_member);
        free_parse(&parser, src, tree);
    }
    /* Lambda as a call argument */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("mylist.sort((a, b) => a.compare(b));", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        azo_node_print_info(tree, stderr, src, 2);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        AZONode *nodes[32];
        unsigned int n = azo_node_flatten(tree, nodes, 32);
        /* there is a FUNCTION (lambda) node in the tree */
        unsigned int has_lambda = 0;
        for (unsigned int i = 0; i < n; i++) if (nodes[i]->term.type == AZO_TERM_FUNCTION) has_lambda = 1;
        TEST_ASSERT_TRUE(has_lambda);
        free_parse(&parser, src, tree);
    }
    /* Parenthesized expression is not a lambda */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("x = (a + b) * 2;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        unsigned int has_lambda = 0;
        for (unsigned int i = 0; i < n; i++) if (nodes[i]->term.type == AZO_TERM_FUNCTION) has_lambda = 1;
        TEST_ASSERT_FALSE(has_lambda);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Lambda with empty body is an error */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("f = (a) => ;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Keywords cannot be used as references */
    {
        const char *srcs[] = {"a.else;", "a.static;", "a.return;", NULL};
        for (int i = 0; srcs[i]; i++) {
            AZOParser parser;
            AZOSource *src;
            AZONode *tree = parse_text(srcs[i], &parser, &src);
            if (tree) azo_node_free_tree(tree);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(1, parser.n_errors, srcs[i]);
            azo_parser_release(&parser);
            az_object_unref((AZObject *) src);
        }
    }
    /* Declaration list: mixed initializations */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("int32 a = 1, b = 2, c;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> DECL_LIST(int32, DECL(a = 1), DECL(b = 2), DECL(c)) */
        TEST_ASSERT_EQUAL_UINT(11, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION_LIST, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_INT32(1, nodes[5]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION, nodes[6]->term.type);
        TEST_ASSERT_EQUAL_INT32(2, nodes[8]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION, nodes[9]->term.type);
        TEST_ASSERT_NULL(nodes[9]->children->next);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Trailing comma in declaration list is an error (also at EOF) */
    {
        const char *srcs[] = {"int32 a,;", "int32 a,", NULL};
        for (int i = 0; srcs[i]; i++) {
            AZOParser parser;
            AZOSource *src;
            AZONode *tree = parse_text(srcs[i], &parser, &src);
            if (tree) azo_node_free_tree(tree);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(1, parser.n_errors, srcs[i]);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(AZO_PARSER_ERROR_SYNTAX, parser.errors[0].code, srcs[i]);
            azo_parser_release(&parser);
            az_object_unref((AZObject *) src);
        }
    }
    /* Declaration at EOF without semicolon is repaired */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("int32 a", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(5, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION_LIST, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SEMICOLON_MISSING, parser.errors[0].code);
        free_parse(&parser, src, tree);
    }
    /* Type alone is not a valid statement */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("int32;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Parenthesized expression (no cast) */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("x = (a + b) * 2;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> ASSIGN(x, BINARY(*(BINARY(+)(a, b), 2))) */
        TEST_ASSERT_EQUAL_UINT(8, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BINARY, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ARITHMETIC_STAR, nodes[3]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BINARY, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ARITHMETIC_PLUS, nodes[4]->term.subtype);
        TEST_ASSERT_EQUAL_INT32(2, nodes[7]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Cast: node span starts at the opening parenthesis */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("x = (int32) a;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> ASSIGN(x, CAST(int32, a)) - cast spans from '(' at offset 4 */
        TEST_ASSERT_EQUAL_UINT(6, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_CAST, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(4, nodes[3]->term.start);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Error inside parenthesized expression propagates (not swallowed as a cast) */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("x = (a + ) b;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_INVALID_START_OF_EXPRESSION, parser.errors[0].code);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Missing closing parenthesis is an error */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("x = (a", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_UNEXPECTED_EOF, parser.errors[0].code);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Chained assignment: flat multi-target node */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("a = b = c = 0;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> ASSIGN(a, b, c, 0) - targets followed by the value */
        TEST_ASSERT_EQUAL_UINT(6, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN_PLAIN, nodes[1]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_CONSTANT, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_INT32(0, nodes[5]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Compound assignment does not chain */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("a += b = 1;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Chain targets must be lvalues */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("a = f() = 1;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SYNTAX, parser.errors[0].code);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Assignment is not an expression (the C trap is closed) */
    {
        const char *srcs[] = {"f(a = 1);", "if (b = true) a = 1;", "x = (a = 1);", NULL};
        for (int i = 0; srcs[i]; i++) {
            AZOParser parser;
            AZOSource *src;
            AZONode *tree = parse_text(srcs[i], &parser, &src);
            if (tree) azo_node_free_tree(tree);
            TEST_ASSERT_GREATER_OR_EQUAL_UINT_MESSAGE(1, parser.n_errors, srcs[i]);
            azo_parser_release(&parser);
            az_object_unref((AZObject *) src);
        }
    }
    /* Two-word primitive type cast */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("x = (complex float) a;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(6, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_CAST, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Parenthesized non-type is never a cast */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("a = (b) * 2;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> ASSIGN(a, BINARY(*(b, 2))) - no CAST node */
        TEST_ASSERT_EQUAL_UINT(6, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BINARY, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ARITHMETIC_STAR, nodes[3]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Parenthesized primitive type alone is the class value, not a cast */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("a = (int32);", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(4, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Class casts are not C-style casts (use 'as' instead) */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("x = (MyClass) a;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Two-word primitive type in declaration */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("complex float c = 1.0;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(6, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION_LIST, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Number literals: bases, suffixes, magnitudes */
    {
        const struct { const char *src; unsigned int az_type; int64_t val; } cases[] = {
            { "x = 42;", AZ_TYPE_INT32, 42 },
            { "x = 0x1F;", AZ_TYPE_INT32, 31 },
            { "x = 0b101;", AZ_TYPE_INT32, 5 },
            { "x = 42u;", AZ_TYPE_UINT32, 42 },
            { "x = 42l;", AZ_TYPE_INT64, 42 },
            { "x = 42ul;", AZ_TYPE_UINT64, 42 },
            { "x = 42lu;", AZ_TYPE_UINT64, 42 },
            { "x = 3000000000;", AZ_TYPE_INT64, 3000000000LL },       /* auto-widen */
            { "x = 3000000000u;", AZ_TYPE_UINT32, 3000000000LL },
            { "x = 0xFF00FF00;", AZ_TYPE_INT64, 0xFF00FF00LL },
            { NULL, 0, 0 }
        };
        for (int i = 0; cases[i].src; i++) {
            AZOParser parser;
            AZOSource *src;
            AZONode *tree = parse_text(cases[i].src, &parser, &src);
            TEST_ASSERT_NOT_NULL(tree);
            AZONode *nodes[16];
            unsigned int n = azo_node_flatten(tree, nodes, 16);
            TEST_ASSERT_EQUAL_UINT(4, n);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(AZO_TERM_CONSTANT, nodes[3]->term.type, cases[i].src);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(cases[i].az_type, nodes[3]->type, cases[i].src);
            if (cases[i].az_type == AZ_TYPE_INT32) TEST_ASSERT_EQUAL_INT32_MESSAGE((int32_t) cases[i].val, nodes[3]->value.v.int32_v, cases[i].src);
            else if (cases[i].az_type == AZ_TYPE_UINT32) TEST_ASSERT_EQUAL_UINT32_MESSAGE((uint32_t) cases[i].val, nodes[3]->value.v.uint32_v, cases[i].src);
            else if (cases[i].az_type == AZ_TYPE_INT64) TEST_ASSERT_EQUAL_INT64_MESSAGE(cases[i].val, nodes[3]->value.v.int64_v, cases[i].src);
            else if (cases[i].az_type == AZ_TYPE_UINT64) TEST_ASSERT_EQUAL_UINT64_MESSAGE((uint64_t) cases[i].val, nodes[3]->value.v.uint64_v, cases[i].src);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(0, parser.n_errors, cases[i].src);
            free_parse(&parser, src, tree);
        }
    }
    /* Negative integer is a prefix operator applied to a positive constant */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("x = -5;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> ASSIGN(x, PREFIX(-, 5)) */
        TEST_ASSERT_EQUAL_UINT(5, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PREFIX, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PREFIX_MINUS, nodes[3]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_CONSTANT, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_INT32(5, nodes[4]->value.v.int32_v);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* new and function behave like other expressions (trailing operators work) */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("new MyObject().someMethod();", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> CALL(MEMBER(NEW(MyObject, args), someMethod), args) */
        TEST_ASSERT_EQUAL_UINT(8, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FUNCTION_CALL, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE_PROPERTY, nodes[2]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_NEW, nodes[3]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LIST, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* new with a member-qualified class name */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("x = new a.b.C(1, 2);", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(12, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_NEW, nodes[3]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LIST, nodes[9]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* member access on a lambda (function definition) */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("x = (() void => {}).class;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> ASSIGN(x, MEMBER(FUNCTION(...), class)) */
        TEST_ASSERT_EQUAL_UINT(9, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE_PROPERTY, nodes[3]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FUNCTION, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Cast qualifiers set term flags */
    {
        const struct { const char *src; uint16_t flags; } cases[] = {
            { "x = (int16) a;", 0 },
            { "x = (int16 exact) a;", AZO_TERM_FLAG_EXACT },
            { NULL, 0 }
        };
        for (int i = 0; cases[i].src; i++) {
            AZOParser parser;
            AZOSource *src;
            AZONode *tree = parse_text(cases[i].src, &parser, &src);
            TEST_ASSERT_NOT_NULL(tree);
            AZONode *nodes[16];
            unsigned int n = azo_node_flatten(tree, nodes, 16);
            TEST_ASSERT_EQUAL_UINT(6, n);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(AZO_TERM_CAST, nodes[3]->term.type, cases[i].src);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(cases[i].flags, nodes[3]->term.flags, cases[i].src);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(0, parser.n_errors, cases[i].src);
            free_parse(&parser, src, tree);
        }
    }
    /* Cast qualifier without cast operand is an error */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("a = (int16 exact);", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SYNTAX, parser.errors[0].code);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Mode blocks parse to BLOCK/PLAIN with the mode flag */
    {
        const struct { const char *src; uint16_t flags; } cases[] = {
            { "finite {}", AZO_TERM_FLAG_FINITE },
            { "saturate {}", AZO_TERM_FLAG_SATURATE },
            { "wrap {}", AZO_TERM_FLAG_WRAP },
            { NULL, 0 }
        };
        for (int i = 0; cases[i].src; i++) {
            AZOParser parser;
            AZOSource *src;
            AZONode *tree = parse_text(cases[i].src, &parser, &src);
            TEST_ASSERT_NOT_NULL(tree);
            AZONode *nodes[8];
            unsigned int n = azo_node_flatten(tree, nodes, 8);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(2, n, cases[i].src);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(AZO_TERM_BLOCK, nodes[1]->term.type, cases[i].src);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(AZO_TERM_BLOCK_PLAIN, nodes[1]->term.subtype, cases[i].src);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(cases[i].flags, nodes[1]->term.flags, cases[i].src);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(0, parser.n_errors, cases[i].src);
            free_parse(&parser, src, tree);
        }
    }
    /* Mode expressions parse to MODE_EXPRESSION with the mode flag */
    {
        const struct { const char *src; uint16_t flags; } cases[] = {
            { "x = finite (y);", AZO_TERM_FLAG_FINITE },
            { "x = saturate (y);", AZO_TERM_FLAG_SATURATE },
            { "x = wrap (y);", AZO_TERM_FLAG_WRAP },
            { NULL, 0 }
        };
        for (int i = 0; cases[i].src; i++) {
            AZOParser parser;
            AZOSource *src;
            AZONode *tree = parse_text(cases[i].src, &parser, &src);
            TEST_ASSERT_NOT_NULL(tree);
            AZONode *nodes[8];
            unsigned int n = azo_node_flatten(tree, nodes, 8);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(5, n, cases[i].src);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(AZO_TERM_MODE_EXPRESSION, nodes[3]->term.type, cases[i].src);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(cases[i].flags, nodes[3]->term.flags, cases[i].src);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(0, parser.n_errors, cases[i].src);
            free_parse(&parser, src, tree);
        }
    }
    /* Declaration qualifiers set term flags on the declaration list */
    {
        const struct { const char *src; uint16_t flags; } cases[] = {
            { "int32 a = 1;", 0 },
            { "static int32 a = 1;", AZO_TERM_FLAG_STATIC },
            { "const int32 a = 1;", AZO_TERM_FLAG_CONST },
            { "final int32 a = 1;", AZO_TERM_FLAG_FINAL },
            { "static final const int32 a = 1;", AZO_TERM_FLAG_STATIC | AZO_TERM_FLAG_CONST | AZO_TERM_FLAG_FINAL },
            { "static const int32 a = 1;", AZO_TERM_FLAG_STATIC | AZO_TERM_FLAG_CONST },
            { "shared const int32 a = 1;", AZO_TERM_FLAG_SHARED | AZO_TERM_FLAG_CONST },
            { "shared final weak const int32 a = 1;", AZO_TERM_FLAG_SHARED | AZO_TERM_FLAG_FINAL | AZO_TERM_FLAG_WEAK | AZO_TERM_FLAG_CONST },
            { NULL, 0 }
        };
        for (int i = 0; cases[i].src; i++) {
            AZOParser parser;
            AZOSource *src;
            AZONode *tree = parse_text(cases[i].src, &parser, &src);
            TEST_ASSERT_NOT_NULL(tree);
            AZONode *nodes[16];
            unsigned int n = azo_node_flatten(tree, nodes, 16);
            TEST_ASSERT_EQUAL_UINT(6, n);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(AZO_TERM_DECLARATION_LIST, nodes[1]->term.type, cases[i].src);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(cases[i].flags, nodes[1]->term.flags, cases[i].src);
            TEST_ASSERT_EQUAL_UINT_MESSAGE(0, parser.n_errors, cases[i].src);
            free_parse(&parser, src, tree);
        }
    }
    /* Attribute reference (->) parses like dot but with REFERENCE_ATTRIBUTE */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("any c = a->b;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(8, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION_LIST, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE_ATTRIBUTE, nodes[5]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[7]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE_MEMBER, nodes[7]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Attribute call: a->b(c) */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("any c = a->b(1);", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(11, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION_LIST, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_DECLARATION, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FUNCTION_CALL, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[6]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE_ATTRIBUTE, nodes[6]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Static block: BLOCK/PLAIN with STATIC flag, sentences as direct children */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("static { a = 1; }", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(5, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK_PLAIN, nodes[1]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FLAG_STATIC, nodes[1]->term.flags & AZO_TERM_FLAG_STATIC);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Qualified block: mode */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("finite { a = 1; }", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK_PLAIN, nodes[1]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FLAG_FINITE, nodes[1]->term.flags & AZO_TERM_FLAG_MODE_MASK);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Qualified block: static + mode combine */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("static finite { a = 1; }", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK_PLAIN, nodes[1]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FLAG_STATIC | AZO_TERM_FLAG_FINITE, nodes[1]->term.flags & (AZO_TERM_FLAG_STATIC | AZO_TERM_FLAG_MODE_MASK));
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Qualified block: finite + saturate combine */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("finite saturate { a = 1; }", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK_PLAIN, nodes[1]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FLAG_FINITE | AZO_TERM_FLAG_SATURATE, nodes[1]->term.flags & AZO_TERM_FLAG_MODE_MASK);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* saturate and wrap may not be combined */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("saturate wrap { a = 1; }", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SYNTAX, parser.errors[0].code);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Computation modes are not declaration qualifiers */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("finite int32 a = 1;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SYNTAX, parser.errors[0].code);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Non-block qualifiers are not allowed on blocks */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("final { a = 1; }", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(1, parser.n_errors);
        TEST_ASSERT_EQUAL_UINT(AZO_PARSER_ERROR_SYNTAX, parser.errors[0].code);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Member block statement: MEMBER_BLOCK [head, BLOCK] (expression statement - needs ;) */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("alfa { a = 1; };", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        TEST_ASSERT_EQUAL_UINT(7, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_MEMBER_BLOCK, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Member block as expression: x = alfa { a = 1; }; */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("x = alfa { a = 1; };", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> ASSIGN(x, MEMBER_BLOCK(alfa, BLOCK(ASSIGN))) */
        TEST_ASSERT_EQUAL_UINT(9, n);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_PROGRAM, nodes[0]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[2]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_MEMBER_BLOCK, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, nodes[5]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[6]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Member block chains with member access: alfa { a = 1; }.beta; */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("x = alfa { a = 1; }.beta;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> ASSIGN(x, REF_PROPERTY(MEMBER_BLOCK(alfa, BLOCK), beta)) */
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE_PROPERTY, nodes[3]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_MEMBER_BLOCK, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Member block on call result: x = new Button(p) { w = 32; }; */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("x = new Button(p) { w = 32; };", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *nodes[16];
        unsigned int n = azo_node_flatten(tree, nodes, 16);
        /* PROGRAM -> ASSIGN(x, MEMBER_BLOCK(NEW(Button, args), BLOCK)) */
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_ASSIGN, nodes[1]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_MEMBER_BLOCK, nodes[3]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, nodes[4]->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_NEW, nodes[4]->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, nodes[8]->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Member block statement without ; is an error */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("alfa { a = 1; }", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_GREATER_THAN_UINT(0, parser.n_errors);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Member block as function argument */
    {
        static const char *text = ""
        "frame.setChild(new TextBox (frame) {\n"
            "setText (\"Welcome\");\n"
        "});";
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text(text, &parser, &src);
        //azo_node_print_info(tree, stderr, src, 0);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Exception declaration (category): KEYWORD(EXCEPTION) [name] */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("exception MyCategory;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *decl = tree->children;
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, decl->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_EXCEPTION, decl->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, decl->children->term.type);
        TEST_ASSERT_NULL(decl->children->next);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Exception declaration (type in categories): KEYWORD(EXCEPTION) [name, cat, cat] */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("exception MyException : IOException, NetworkException;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *decl = tree->children;
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, decl->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_EXCEPTION, decl->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, decl->children->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, decl->children->next->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, decl->children->next->next->term.type);
        TEST_ASSERT_NULL(decl->children->next->next->next);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Exception declaration without name is an error */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("exception;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_GREATER_THAN_UINT(0, parser.n_errors);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Exception declaration with empty category list is an error */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("exception MyException :;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_GREATER_THAN_UINT(0, parser.n_errors);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Throw: KEYWORD(THROW) [call] */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("throw MyException(\"Something bad happened\", value);", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *thr = tree->children;
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, thr->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_THROW, thr->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FUNCTION_CALL, thr->children->term.type);
        TEST_ASSERT_NULL(thr->children->next);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Rethrow: KEYWORD(THROW) [reference] */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("throw e;", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *thr = tree->children;
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, thr->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_THROW, thr->term.subtype);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, thr->children->term.type);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Bare throw is an error */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("throw;", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_GREATER_THAN_UINT(0, parser.n_errors);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Try with catch-all: KEYWORD(TRY) [BLOCK, CATCH [ref, LIST(empty), BLOCK]] */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("try { a = 1; } catch (e) { b = 2; }", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *try_node = tree->children;
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_KEYWORD, try_node->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_TRY, try_node->term.subtype);
        /* Body */
        AZONode *body = try_node->children;
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, body->term.type);
        TEST_ASSERT_EQUAL_UINT(0, body->term.flags & (AZO_TERM_FLAG_STATIC | AZO_TERM_FLAG_MODE_MASK));
        /* Catch clause */
        AZONode *clause = body->next;
        TEST_ASSERT_NOT_NULL(clause);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_CATCH, clause->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, clause->children->term.type);
        AZONode *filters = clause->children->next;
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LIST, filters->term.type);
        TEST_ASSERT_NULL(filters->children);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, filters->next->term.type);
        TEST_ASSERT_NULL(filters->next->next);
        TEST_ASSERT_NULL(clause->next);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Try with qualified blocks and filters */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("try finite { a = 1; } catch (e : NonFinite, Arithmetic) wrap { b = 2; }", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *try_node = tree->children;
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_TRY, try_node->term.subtype);
        /* Body carries the finite flag */
        AZONode *body = try_node->children;
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, body->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FLAG_FINITE, body->term.flags & AZO_TERM_FLAG_MODE_MASK);
        /* Catch with two filters */
        AZONode *clause = body->next;
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_CATCH, clause->term.type);
        AZONode *filters = clause->children->next;
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LIST, filters->term.type);
        TEST_ASSERT_NOT_NULL(filters->children);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, filters->children->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_REFERENCE, filters->children->next->term.type);
        TEST_ASSERT_NULL(filters->children->next->next);
        /* Catch body carries the wrap flag */
        AZONode *cbody = filters->next;
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_BLOCK, cbody->term.type);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_FLAG_WRAP, cbody->term.flags & AZO_TERM_FLAG_MODE_MASK);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Try with multiple catch clauses */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("try { } catch (e : IOException) { } catch (e) { }", &parser, &src);
        TEST_ASSERT_NOT_NULL(tree);
        AZONode *try_node = tree->children;
        TEST_ASSERT_EQUAL_UINT(AZO_KEYWORD_TRY, try_node->term.subtype);
        AZONode *c1 = try_node->children->next;
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_CATCH, c1->term.type);
        TEST_ASSERT_NOT_NULL(c1->children->next->children);
        AZONode *c2 = c1->next;
        TEST_ASSERT_NOT_NULL(c2);
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_CATCH, c2->term.type);
        TEST_ASSERT_NULL(c2->children->next->children);
        TEST_ASSERT_NULL(c2->next);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        free_parse(&parser, src, tree);
    }
    /* Try without catch is an error */
    {
        AZOParser parser;
        AZOSource *src;
        AZONode *tree = parse_text("try { a = 1; }", &parser, &src);
        if (tree) azo_node_free_tree(tree);
        TEST_ASSERT_GREATER_THAN_UINT(0, parser.n_errors);
        azo_parser_release(&parser);
        az_object_unref((AZObject *) src);
    }
    /* Map literal: {k: v} produces LITERAL_MAP, {:} is the empty map, {a, b} stays an array */
    {
        AZOParser parser;
        AZOSource *src;
        /* {k: v, k2: v2} -> LITERAL_MAP with [k, v, k, v] children */
        AZONode *tree = parse_text("return {1: 2, 3: 4};", &parser, &src);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        AZONode *map = tree->children->children;
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LITERAL_MAP, map->term.type);
        unsigned int count = 0;
        for (AZONode *c = map->children; c; c = c->next) count++;
        TEST_ASSERT_EQUAL_UINT(4, count);
        free_parse(&parser, src, tree);
        /* {:} -> empty LITERAL_MAP */
        tree = parse_text("return {:};", &parser, &src);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        map = tree->children->children;
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LITERAL_MAP, map->term.type);
        TEST_ASSERT_NULL(map->children);
        free_parse(&parser, src, tree);
        /* {a, b} -> still an array literal */
        tree = parse_text("return {1, 2};", &parser, &src);
        TEST_ASSERT_EQUAL_UINT(0, parser.n_errors);
        map = tree->children->children;
        TEST_ASSERT_EQUAL_UINT(AZO_TERM_LITERAL_ARRAY, map->term.type);
        free_parse(&parser, src, tree);
    }
}
