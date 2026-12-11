/* Parser tests */

#include <string.h>

#include <arikkei/arikkei-strlib.h>
#include <az/az.h>
#include <az/object.h>
#include <az/extend.h>
#include <az/function.h>
#include <az/io/buffer-output-stream.h>
#include <az/io/os-output-stream.h>
#include <az/classes/active-object.h>

#include <azo/source.h>
#include <azo/parser.h>
#include <azo/node.h>
#include <azo/keyword.h>
#include <azo/operator.h>
#include <azo/errors.h>
#include <azo/context.h>
#include <azo/compiler/resolver.h>
#include <azo/compiler/optimizer.h>

#include "unity/unity.h"
#include "test.h"

/*
 * A test object with the following properties:
 * - new(string): TestObject (static)
 * - build(string): TestObject (static)
 * - text: string
 * - onPrint1: function (int32) int32
 * - onPrint2: function (any, int32) int32
 * - prop: any
 */
typedef struct _TestObject TestObject;
typedef struct _TestObjectClass TestObjectClass;

#define TYPE_TESTOBJ test_object_get_type()

unsigned int test_object_get_type();

static AZODataBlock static_data = {0};
static AZOContext *globals = NULL;
static AZBufferOutputStream *bostream = NULL;
static AZOSOutputStream *osostream = NULL;

static int
test_program_with_this(AZOContext *ctx, const char *text, const AZImplementation *this_impl, void *this_inst,
	unsigned int n_args, const char *arg_names[], const AZImplementation *arg_impls[], const AZValue *arg_vals[],
	const unsigned int ret_type, const AZImplementation **ret_impl, AZValue *ret_val)
{
    AZOSource *src = azo_source_new_static((const uint8_t *) "test-source", (const uint8_t *) text, strlen(text));

	AZOParser parser;
	azo_parser_setup (&parser, src);
	AZONode *tree = azo_parser_parse(&parser);
	if (print_tree) {
        fprintf(stderr, "Parser tree:\n");
		azo_node_print_info(tree, stderr, src, 0);
	}

    AZOCompiler comp;
	azo_compiler_setup(&comp, globals, src);
    comp.debug = 1;

    unsigned int arg_types[32];
    for (unsigned int i = 0; i < n_args; i++) {
        arg_types[i] = AZ_IMPL_TYPE(arg_impls[i]);
    }
	AZOCompilerContext comp_ctx = {
		/* Member programs (this_impl without instance): the signature includes 'this' as argument 0 */
		.signature = (this_impl && !this_inst)
			? az_function_signature_new_with_this(0, AZ_IMPL_TYPE (this_impl), ret_type, n_args, arg_types)
			: az_function_signature_new (0, ret_type, n_args, arg_types),
		.exception_mask = AZO_COMPILER_DEFAULT_EXCEPTION_MASK,
		.calc_mode = AZO_CALCULATE_MODE_SATURATE
	};
	if (!this_impl) {
		comp_ctx.frame = azo_compiler_new_frame(&comp, NULL, 0, comp_ctx.signature);
		comp_ctx.this_variant = AZO_COMPILER_NO_THIS;
	} else if (!this_inst) {
		comp_ctx.frame = azo_compiler_new_frame(&comp, NULL, 0, comp_ctx.signature);
		/* This is argument 0 */
		AZOVariable *var = azo_frame_declare_this(comp_ctx.frame, AZ_IMPL_TYPE(this_impl));
		comp_ctx.this_variant = AZO_COMPILER_THIS_IS_STACK;
		comp_ctx.this_var_pos = var->pos;
	} else {
		comp_ctx.frame = azo_compiler_new_frame(&comp, NULL, 0, comp_ctx.signature);
		comp_ctx.this_variant = AZO_COMPILER_THIS_IS_SHARED;
		comp_ctx.this_static_pos = azo_frame_append(comp_ctx.frame, this_impl, this_inst);
	}
	for (unsigned int i = 0; i < n_args; ++i) {
		AZString *str = az_string_new((const uint8_t *) arg_names[i]);
		azo_frame_declare_variable(comp_ctx.frame, str, AZ_IMPL_TYPE(arg_impls[i]), 0);
	}

	int result = azo_compiler_resolve_program(&comp, &comp_ctx, tree);
    if (print_tree) {
        fprintf(stderr, "Resolved tree:\n");
    	azo_node_print_info(tree, stderr, src, 0);
    }
	if (result != 0) {
		azo_parser_release (&parser);
		azo_source_unref(src);
		azo_compiler_release(&comp);
		return 1;
	}
	//azo_node_print_info(tree, stderr, src, 0);
	AZOOptimizer opt;
	azo_optimizer_setup(&opt, &comp);
	result = azo_compiler_optimize_program(&opt, &comp_ctx, tree, AZO_OPTIMIZER_FLAG_ALL);
	azo_optimizer_release(&opt);
    if (print_tree) {
        fprintf(stderr, "Optimized tree:\n");
       	azo_node_print_info(tree, stderr, src, 0);
    }
	if (result != 0) {
		azo_parser_release (&parser);
		azo_source_unref(src);
		azo_compiler_release(&comp);
		return 1;
	}

	AZOProgram *prog = azo_compiler_compile (&comp, &comp_ctx, tree, src);
    if (!prog) return 1;
    if (print_code) azo_program_print_bytecode(prog);

    azo_interpreter_init(ctx->intr);
    azo_context_clear_exception(ctx);
    azo_program_interpret_vals(prog, ctx->intr, &static_data, n_args, arg_impls, arg_vals, ret_impl, ret_val, AZ_VALUE_MAX_SIZE);
    azo_program_unref(prog);
    az_object_unref((AZObject *) src);
    return 0;
}

static const char *simple_src = ""
"any func = (int32 i) int32 => { return i; };\n"
"return func(42);\n";

static const char *simple_src2 = ""
"any func = (int32 i) int32 => i;\n"
"return func(425);\n";

static const char *function_src = ""
"any a = (int32 a, int32 b) int32 => {\n"
"    for (int32 i = 0; i < b; i++) a = a + 1;\n"
"    return a;\n"
"};\n"
"int32 c = a(100, 28);\n"
"return c;\n";

void
test_function(void)
{
    az_init();
    globals = azo_context_new();
    azo_context_define_basic_types(globals);
    azo_context_define_class_by_str(globals, (const uint8_t *) "TestObject", TYPE_TESTOBJ);
    bostream = (AZBufferOutputStream *) az_instance_new(AZ_TYPE_BUFFER_OUTPUT_STREAM);
    osostream = (AZOSOutputStream *) az_instance_new(AZ_TYPE_OS_OUTPUT_STREAM);
    osostream->file = stdout;

    const AZImplementation *arg_impls[16];
	const AZValue *arg_vals[16];
    AZValue vals[16];

    arg_impls[0] = AZ_IMPL_FROM_TYPE(AZ_TYPE_BUFFER_OUTPUT_STREAM);
    az_value_set_raw(AZ_IMPL_FROM_TYPE(AZ_TYPE_BUFFER_OUTPUT_STREAM), &vals[0], bostream);
    arg_vals[0] = &vals[0];
    arg_impls[1] = AZ_IMPL_FROM_TYPE(AZ_TYPE_OS_OUTPUT_STREAM);
    az_value_set_raw(AZ_IMPL_FROM_TYPE(AZ_TYPE_OS_OUTPUT_STREAM), &vals[1], osostream);
    arg_vals[1] = &vals[1];
	arg_impls[2] = AZ_IMPL_FROM_TYPE(AZ_TYPE_INT32);
	vals[2].int32_v = 31;
	arg_vals[2] = &vals[2];
	arg_impls[3] = AZ_IMPL_FROM_TYPE(AZ_TYPE_INT32);
	vals[3].int32_v = 3;
	arg_vals[3] = &vals[3];
	const char *arg_names[] = {"bofs", "ofs", "a_i32", "b_i32"};
    const AZImplementation *ret_impl;
    AZValue ret_val;

	/* Simple program runs */
    {
        print_tree = 0;
        TEST_ASSERT(test_program_with_this(globals, simple_src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(AZ_IMPL_FROM_TYPE(AZ_TYPE_INT32), ret_impl);
        TEST_ASSERT_EQUAL_INT(42, ret_val.int32_v);
        print_tree = 0;
    }
    {
        static const char *src = ""
            "any func = (int32 i) int32 => i;\n"
            "return func(425);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(AZ_IMPL_FROM_TYPE(AZ_TYPE_INT32), ret_impl);
        TEST_ASSERT_EQUAL_INT(425, ret_val.int32_v);
    }
	/* Multiple variables */
    {
        TEST_ASSERT(test_program_with_this(globals, function_src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(AZ_IMPL_FROM_TYPE(AZ_TYPE_INT32), ret_impl);
        TEST_ASSERT_EQUAL_INT(128, ret_val.int32_v);
    }
	/* Variadic lambda: fixed arguments are passed correctly with any count of extras */
    {
        static const char *src = ""
            "function f = (int32 a, int32... rest) int32 => a;\n"
            "return f(10) + f(20, 30) + f(40, 50, 60);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(AZ_IMPL_FROM_TYPE(AZ_TYPE_INT32), ret_impl);
        TEST_ASSERT_EQUAL_INT(70, ret_val.int32_v);
    }
	/* Variadic lambda: several fixed arguments followed by the variadic tail */
    {
        static const char *src = ""
            "function f = (int32 a, int32 b, int32... rest) int32 => a + b;\n"
            "return f(1, 2) + f(10, 20, 30) + f(100, 200, 300, 400);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(AZ_IMPL_FROM_TYPE(AZ_TYPE_INT32), ret_impl);
        TEST_ASSERT_EQUAL_INT(333, ret_val.int32_v);
    }
	/* Variadic tail: .length yields the extra argument count */
    {
        static const char *src = ""
            "function f = (int32 a, int32... rest) int32 => rest.length;\n"
            "return f(1) + f(1, 2) + f(1, 2, 3, 4);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(AZ_IMPL_FROM_TYPE(AZ_TYPE_INT32), ret_impl);
        TEST_ASSERT_EQUAL_INT(4, ret_val.int32_v);
    }
	/* Variadic tail: indexed access and iteration */
    {
        static const char *src = ""
            "function f = (int32... rest) int32 => { int32 s = 0; for (int32 i = 0; i < rest.length; i++) { s = s + rest[i]; } return s; }\n"
            "return f(1, 2, 3, 4);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(AZ_IMPL_FROM_TYPE(AZ_TYPE_INT32), ret_impl);
        TEST_ASSERT_EQUAL_INT(10, ret_val.int32_v);
    }
	/* Variadic tail: out-of-bounds index throws */
    {
        static const char *src = ""
            "function f = (int32... rest) int32 => rest[5];\n"
            "return f(1, 2);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_OUT_OF_BOUNDS, globals->az_ctx.exc.type);
        azo_context_clear_exception(globals);
    }
	/* Variadic tail: bare use as a general value fails to resolve */
    {
        static const char *src = ""
            "function f = (int32... rest) int32 => rest;\n"
            "return f(1);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) != 0);
    }
	/* Variadic tail: it cannot be captured by a nested closure */
    {
        static const char *src = ""
            "function f = (int32... rest) => { function g = () => rest[0]; return g(); }\n"
            "return f(1);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) != 0);
    }
    /* Unresolved function name fails compile-time */
    {
        static const char *src =
            "wat.print(42);\n";
        TestObject *tobj = (TestObject *) az_object_new(TYPE_TESTOBJ);
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) != 0);
    }
    /* Unresolved function name in this context fails run-time */
    {
        static const char *src =
            "wat.print(42);\n";
        TestObject *tobj = (TestObject *) az_object_new(TYPE_TESTOBJ);
        TEST_ASSERT(test_program_with_this(globals, src, AZ_IMPL_FROM_TYPE(TYPE_TESTOBJ), tobj, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(NULL, ret_impl);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_NULL_DEREFERENCE, globals->az_ctx.exc.type);
    }
    /* Capturing lambda */
    {
        print_tree = 0;
        static const char *src =
            "function test = () => {\n"
            "    int32 a = 1;\n"
            "    int32 b = 2;\n"
            "    bofs.print(\"a + b = \");\n"
            "    bofs.printLn(a + b);\n"
            "    a = 3;\n"
            "    bofs.print(\"a + b = \");\n"
            "    bofs.printLn(a + b);\n"
            "};\n"
            "test();\n";
		az_buffer_output_stream_reset(bostream);
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(NULL, ret_impl);
        char *str = strndup((const char *) bostream->buffer, bostream->pos);
        fprintf(stderr, "Output: %s\n", str);
        TEST_ASSERT_EQUAL_STRING("a + b = 3\na + b = 5\n", str);
        free(str);
        print_tree = 0;
    }
    /* The same program with global this */
    {
        static const char *src =
            "function test = () => {\n"
            "    int32 a = 1;\n"
            "    int32 b = 2;\n"
            "    bofs.print(\"a + b = \");\n"
            "    bofs.printLn(a + b);\n"
            "    a = 3;\n"
            "    bofs.print(\"a + b = \");\n"
            "    bofs.printLn(a + b);\n"
            "};\n"
            "test();\n";
		az_buffer_output_stream_reset(bostream);
        int32_t this_val = 42;
        TEST_ASSERT(test_program_with_this(globals, src, AZ_IMPL_FROM_TYPE(AZ_TYPE_INT32), &this_val, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(NULL, ret_impl);
        char *str = strndup((const char *) bostream->buffer, bostream->pos);
        fprintf(stderr, "Output: %s\n", str);
        TEST_ASSERT_EQUAL_STRING("a + b = 3\na + b = 5\n", str);
        free(str);
    }
    /* The same program in this context */
    {
        static const char *src =
            "a_i32 {\n"
            "function test = () => {\n"
            "    int32 a = 1;\n"
            "    int32 b = 2;\n"
            "    bofs.print(\"a + b = \");\n"
            "    bofs.printLn(a + b);\n"
            "    a = 3;\n"
            "    bofs.print(\"a + b = \");\n"
            "    bofs.printLn(a + b);\n"
            "};\n"
            "test();\n"
            "}\n";
		az_buffer_output_stream_reset(bostream);
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(NULL, ret_impl);
        char *str = strndup((const char *) bostream->buffer, bostream->pos);
        fprintf(stderr, "Output: %s\n", str);
        TEST_ASSERT_EQUAL_STRING("a + b = 3\na + b = 5\n", str);
        free(str);
    }
    /* Assigning property function with full signature and calling with implicit 'this' succeeds */
    {
        static const char *src =
            "print_tobj_i32 = (any x, int32 val) int32 => {\n"
            "    ofs.printLn(val);\n"
            "    return val;\n"
            "};\n"
            "print_tobj_i32(42);\n";
        TestObject *tobj = (TestObject *) az_object_new(TYPE_TESTOBJ);
        TEST_ASSERT(test_program_with_this(globals, src, AZ_IMPL_FROM_TYPE(TYPE_TESTOBJ), tobj, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(NULL, ret_impl);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_NONE, globals->az_ctx.exc.type);
    }
    /* Assigning property with clearly wrong signature fails */
    {
        static const char *src =
            "print_tobj_i32 = (any x, int32 val, float val2) => {\n"
            "    ofs.printLn(val);\n"
            "};\n"
            "print_tobj_i32(42);\n";
        TestObject *tobj = (TestObject *) az_object_new(TYPE_TESTOBJ);
        TEST_ASSERT(test_program_with_this(globals, src, AZ_IMPL_FROM_TYPE(TYPE_TESTOBJ), tobj, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(NULL, ret_impl);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_INVALID_VALUE, globals->az_ctx.exc.type);
    }
    /* Property function */
    /* Missing property fails */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj.noSuchFunction(1,2,3);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_NOT_FOUND, globals->az_ctx.exc.type);
    }
    /* Clearly wrong signature fails */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj.func(1,2,3);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_SIGNATURE_MISMATCH, globals->az_ctx.exc.type);
    }
    /* Overloaded function is resolved to exact first */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "return tobj.func(1);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_IMPL_TYPE(ret_impl), AZ_TYPE_INT32);
        TEST_ASSERT_EQUAL_INT32(1000, ret_val.int32_v);
    }
    /* Overloaded function is resolved to member after exact */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "return tobj.func(\"a\");\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_IMPL_TYPE(ret_impl), AZ_TYPE_INT32);
        TEST_ASSERT_EQUAL_INT32(1001, ret_val.int32_v);
    }
    /* Non-function members are resolved to exact signature */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj.prop = (int32 a, int64 b) int32 => {return 1002;};\n"
            "return tobj.prop(1, 2);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_IMPL_TYPE(ret_impl), AZ_TYPE_INT32);
        TEST_ASSERT_EQUAL_INT32(1002, ret_val.int32_v);
    }
    /* Non-function members are resolved to member signature */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj.prop = (TestObject tobj, int32 a, int64 b) int32 => {return 1003;};\n"
            "return tobj.prop(1, 2);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_IMPL_TYPE(ret_impl), AZ_TYPE_INT32);
        TEST_ASSERT_EQUAL_INT32(1003, ret_val.int32_v);
    }
    /* A function with 32 arguments (the signature maximum) compiles and runs */
    {
        print_tree = 0;
        print_code = 0;
        static char src[4096];
        char params[2048], call_args[2048];
        params[0] = 0;
        call_args[0] = 0;
        for (int i = 0; i < 32; i++) {
            sprintf(params + strlen(params), "%sint32 a%d", (i) ? ", " : "", i);
            sprintf(call_args + strlen(call_args), "%s%d", (i) ? ", " : "", i + 1);
        }
        sprintf(src, "any func = (%s) int32 => {return a31;};\nreturn func(%s);\n", params, call_args);
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_NONE, globals->az_ctx.exc.type);
        TEST_ASSERT_EQUAL_INT32(32, ret_val.int32_v);
    }
    /* A member call with 31 arguments ('this' fills the last signature slot) compiles and runs */
    {
        print_tree = 0;
        print_code = 0;
        static char src[4096];
        char params[2048], call_args[2048];
        params[0] = 0;
        call_args[0] = 0;
        for (int i = 0; i < 31; i++) {
            sprintf(params + strlen(params), "%sint32 a%d", (i) ? ", " : "", i);
            sprintf(call_args + strlen(call_args), "%s%d", (i) ? ", " : "", i + 1);
        }
        sprintf(src,
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj.prop = (TestObject t, %s) int32 => {return a30;};\n"
            "return tobj.prop(%s);\n", params, call_args);
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_NONE, globals->az_ctx.exc.type);
        TEST_ASSERT_EQUAL_INT32(31, ret_val.int32_v);
        /* A member call with 32 arguments does not compile ('this' + 32 would overflow the signature) */
        sprintf(src,
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj.prop = (TestObject t, int32 a) int32 => {return a;};\n"
            "tobj.prop(%s, 32);\n", call_args);
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) != 0);
    }
    /* Member block as function argument creates local 'this' context */
    {
        print_tree = 0;
        static const char *src =
            "bofs.print(new TestObject(\"Hello\") {\n"
            "  text = \"Welcome\";\n"
            "});\n";
		az_buffer_output_stream_reset(bostream);
        TestObject *tobj = (TestObject *) az_object_new(TYPE_TESTOBJ);
        TEST_ASSERT(test_program_with_this(globals, src, AZ_IMPL_FROM_TYPE(TYPE_TESTOBJ), tobj, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(NULL, ret_impl);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_NONE, globals->az_ctx.exc.type);
        char *str = strndup((const char *) bostream->buffer, bostream->pos);
        fprintf(stderr, "Output: %s\n", str);
        TEST_ASSERT_EQUAL_STRING("Welcome", str);
        free(str);
    }
    /* Member block with locals in argument position: surrounding values are not clobbered */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj.prop = (int32 a, any obj, int32 b) int32 => {return a * 100 + b;};\n"
            "return tobj.prop(1, new TestObject(\"x\") { int32 q = 5; bofs.printLn(q); }, 2);\n";
	az_buffer_output_stream_reset(bostream);
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_NONE, globals->az_ctx.exc.type);
        TEST_ASSERT_EQUAL_INT32(102, ret_val.int32_v);
        char *str = strndup((const char *) bostream->buffer, bostream->pos);
        TEST_ASSERT_EQUAL_STRING("5\n", str);
        free(str);
    }
    /* try/catch inside a member block inside an expression: the exception reaches the binding slot */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj.prop = (int32 a, any obj, int32 b) int32 => {return a * 100 + b;};\n"
            "return tobj.prop(1, new TestObject(\"x\") { try { throw IntegerOverflow(\"boom\", 7); } catch (e : IntegerOverflow) { bofs.printLn((int32) e.type); } }, 2);\n";
	az_buffer_output_stream_reset(bostream);
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_NONE, globals->az_ctx.exc.type);
        TEST_ASSERT_EQUAL_INT32(102, ret_val.int32_v);
        char *str = strndup((const char *) bostream->buffer, bostream->pos);
        fprintf(stderr, "Output: %s\n", str);
        char expected[16];
        sprintf(expected, "%d\n", AZO_EXCEPTION_INTEGER_OVERFLOW);
        TEST_ASSERT_EQUAL_STRING(expected, str);
        free(str);
    }
    /* Attribute functions */
    /* Calling missing attribute throws NULL_DEREFERENCE */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj->doSomething(1,2,3);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_NULL_DEREFERENCE, globals->az_ctx.exc.type);
    }
    /* Calling non-function throws INVALID_TYPE */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj->doSomething = \"Do something!\";\n"
            "tobj->doSomething(1,2,3);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_INVALID_TYPE, globals->az_ctx.exc.type);
    }
    /* Calling with wrong signature throws SIGNATURE_MISMATCH */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj->doSomething = (int32 arg) => {return arg;};\n"
            "tobj->doSomething(1,2,3);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_SIGNATURE_MISMATCH, globals->az_ctx.exc.type);
    }
    /* Calling with exact signature suceeds */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj->doSomething = (int32 arg) int32 => {return arg;};\n"
            "return tobj->doSomething(123);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_NONE, globals->az_ctx.exc.type);
        TEST_ASSERT_EQUAL_UINT32(AZ_IMPL_TYPE(ret_impl), AZ_TYPE_INT32);
        TEST_ASSERT_EQUAL_INT32(ret_val.int32_v, 123);
    }
    /* Attribute lambda signature is exact */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj->doSomething = (int32 arg) int32 => {return arg;};\n"
            "function f = tobj->doSomething;\n"
            "return f(123);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_NONE, globals->az_ctx.exc.type);
        TEST_ASSERT_EQUAL_UINT32(AZ_IMPL_TYPE(ret_impl), AZ_TYPE_INT32);
        TEST_ASSERT_EQUAL_INT32(ret_val.int32_v, 123);
    }
    /* Calling static with exact signature suceeds */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "function doSomething = (int32 arg) int32 => {return arg;};\n"
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj->doSomething = doSomething;\n"
            "return tobj->doSomething(123);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_NONE, globals->az_ctx.exc.type);
        TEST_ASSERT_EQUAL_UINT32(AZ_IMPL_TYPE(ret_impl), AZ_TYPE_INT32);
        TEST_ASSERT_EQUAL_INT32(ret_val.int32_v, 123);
    }
    /* Calling static with method signature suceeds */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "function doSomething = (TestObject tobj, int32 arg) int32 => {return arg;};\n"
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj->doSomething = doSomething;\n"
            "return tobj->doSomething(123);\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_NONE, globals->az_ctx.exc.type);
        TEST_ASSERT_EQUAL_UINT32(AZ_IMPL_TYPE(ret_impl), AZ_TYPE_INT32);
        TEST_ASSERT_EQUAL_INT32(ret_val.int32_v, 123);
    }

    /* Calling in member context */
    /* Property has priority over attribute */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj.prop = (int32 a, int64 b) int32 => {return 1010;};\n"
            "tobj->prop = (int32 arg, int64 b) int32 => {return 1011;};\n"
            "tobj {\n"
            "    return prop(123, 456);\n"
            "}\n";
        TEST_ASSERT(test_program_with_this(globals, src, NULL, NULL, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_NONE, globals->az_ctx.exc.type);
        TEST_ASSERT_EQUAL_UINT32(AZ_IMPL_TYPE(ret_impl), AZ_TYPE_INT32);
        TEST_ASSERT_EQUAL_INT32(ret_val.int32_v, 1010);
    }

    /* new TestObject("Hello") */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "bofs.print(tobj.text);\n";
		az_buffer_output_stream_reset(bostream);
        TestObject *tobj = (TestObject *) az_object_new(TYPE_TESTOBJ);
        TEST_ASSERT(test_program_with_this(globals, src, AZ_IMPL_FROM_TYPE(TYPE_TESTOBJ), tobj, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(NULL, ret_impl);
        char *str = strndup((const char *) bostream->buffer, bostream->pos);
        fprintf(stderr, "Output: %s\n", str);
        TEST_ASSERT_EQUAL_STRING("Hello", str);
        free(str);
    }
    /* Explicit static call */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = TestObject.build(\"Hello\");\n"
            "bofs.print(tobj.text);\n";
		az_buffer_output_stream_reset(bostream);
        TestObject *tobj = (TestObject *) az_object_new(TYPE_TESTOBJ);
        TEST_ASSERT(test_program_with_this(globals, src, AZ_IMPL_FROM_TYPE(TYPE_TESTOBJ), tobj, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(NULL, ret_impl);
        char *str = strndup((const char *) bostream->buffer, bostream->pos);
        fprintf(stderr, "Output: %s\n", str);
        TEST_ASSERT_EQUAL_STRING("built: Hello", str);
        free(str);
    }
    /* Set a property member with full signature and call as member */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj.print_tobj_i32 = (TestObject tobj, int32 arg) int32 => {bofs.print(arg + 5);return arg + 5;};\n"
            "tobj.print_tobj_i32(37);\n";
		az_buffer_output_stream_reset(bostream);
        TestObject *tobj = (TestObject *) az_object_new(TYPE_TESTOBJ);
        TEST_ASSERT(test_program_with_this(globals, src, AZ_IMPL_FROM_TYPE(TYPE_TESTOBJ), tobj, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(NULL, ret_impl);
        char *str = strndup((const char *) bostream->buffer, bostream->pos);
        fprintf(stderr, "Output: %s\n", str);
        TEST_ASSERT_EQUAL_STRING("42", str);
        free(str);
    }
    /* A short lambda assigned to a member-signature property is adapted to the
     * member form: the receiver is elided from the slot signature and the closure
     * is stored with the full member signature and a skip-receiver flag */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj.print_tobj_i32 = (int32 arg) int32 => {bofs.print(arg + 5);return arg + 5;};\n"
            "tobj.print_tobj_i32(37);\n";
		az_buffer_output_stream_reset(bostream);
        TestObject *tobj = (TestObject *) az_object_new(TYPE_TESTOBJ);
        TEST_ASSERT(test_program_with_this(globals, src, AZ_IMPL_FROM_TYPE(TYPE_TESTOBJ), tobj, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(NULL, ret_impl);
        char *str = strndup((const char *) bostream->buffer, bostream->pos);
        fprintf(stderr, "Output: %s\n", str);
        TEST_ASSERT_EQUAL_STRING("42", str);
        free(str);
    }
    /* The adapted lambda captures 'this' (the assignment target): the receiver is
     * dropped at invoke, so 'this' inside the body is the property owner */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "tobj.print_tobj_i32 = (int32 arg) int32 => {bofs.print(this.text);return arg;};\n"
            "tobj.print_tobj_i32(37);\n";
		az_buffer_output_stream_reset(bostream);
        TestObject *tobj = (TestObject *) az_object_new(TYPE_TESTOBJ);
        TEST_ASSERT(test_program_with_this(globals, src, AZ_IMPL_FROM_TYPE(TYPE_TESTOBJ), tobj, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(NULL, ret_impl);
        char *str = strndup((const char *) bostream->buffer, bostream->pos);
        fprintf(stderr, "Output: %s\n", str);
        TEST_ASSERT_EQUAL_STRING("Hello", str);
        free(str);
    }
    /* Only a directly created lambda is adapted: assigning a stored lambda to a
     * member-signature property is a plain store, and the signature mismatch fails */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "TestObject tobj = new TestObject(\"Hello\");\n"
            "any a = (int32 arg) int32 => {return arg;};\n"
            "tobj.print_tobj_i32 = a;\n";
        TestObject *tobj = (TestObject *) az_object_new(TYPE_TESTOBJ);
        TEST_ASSERT(test_program_with_this(globals, src, AZ_IMPL_FROM_TYPE(TYPE_TESTOBJ), tobj, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_UINT32(AZ_EXCEPTION_INVALID_VALUE, globals->az_ctx.exc.type);
    }
    /* A complex program */
    {
        static const char *src =
            "any all = {1, 2, 3, 4, 5, 6, 7 ,8, 9, 10};\n"
            "cnt = (any set) => {\n"
            "    for (uint32 i = 0; i < all.length; i++) {\n"
            "        bofs.print(set.contains(all[i]));\n"
            "        bofs.print(\" \");\n"
            "    }\n"
            "};\n"
            "cnt({2, 4, 6, 7, 9});\n";
		az_buffer_output_stream_reset(bostream);
        TestObject *tobj = (TestObject *) az_object_new(TYPE_TESTOBJ);
        TEST_ASSERT(test_program_with_this(globals, src, AZ_IMPL_FROM_TYPE(TYPE_TESTOBJ), tobj, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(NULL, ret_impl);
        char *str = strndup((const char *) bostream->buffer, bostream->pos);
        fprintf(stderr, "Output: %s\n", str);
        TEST_ASSERT_EQUAL_STRING("false true false true false true true false true false ", str);
        free(str);
    }
    /* A bit more complex call */
    {
        print_tree = 0;
        print_code = 0;
        static const char *src =
            "all = { 1, 2, 3, 4, 5 };\n"
            "odd = { 1, 3, 5 };\n"
            "function wearsAny = (any set) boolean => {\n"
            "for (uint32 i = 0; i < all.length; i++) {\n"
            "    if (set.contains(set[i])) return true;\n"
            "}\n"
            "return false;\n"
            "};\n"
            "find = (any obj, any set) => {\n"
            "  for (uint32 i = 0; i < all.length; i++) {\n"
            "    bofs.print(set.contains(all[i]));\n"
            "    bofs.print(\" \");\n"
            "  }\n"
            "};\n"
            "find (odd);\n";
		az_buffer_output_stream_reset(bostream);
        TestObject *tobj = (TestObject *) az_object_new(TYPE_TESTOBJ);
        TEST_ASSERT(test_program_with_this(globals, src, AZ_IMPL_FROM_TYPE(TYPE_TESTOBJ), tobj, 4, arg_names, arg_impls, arg_vals, AZ_TYPE_NONE, &ret_impl, &ret_val) == 0);
        TEST_ASSERT_EQUAL_PTR(NULL, ret_impl);
        char *str = strndup((const char *) bostream->buffer, bostream->pos);
        fprintf(stderr, "Output: %s\n", str);
        TEST_ASSERT_EQUAL_STRING("true false true false true ", str);
        free(str);
    }
}

/* An non-abstact ActiveObject subclass for property/attribute/static tests */
struct _TestObject {
	AZActiveObject object;

    AZString *text;

    AZPackedValue onPrint1;
	AZPackedValue onPrint2;
    AZPackedValue prop;
};

struct _TestObjectClass {
	AZActiveObjectClass object_class;
};

static void test_object_class_init (TestObjectClass *klass);
static void test_object_finalize(const TestObjectClass *klass, TestObject *tobj);

static const AZFunctionSignature *sig_i32 = NULL;
static const AZFunctionSignature *sig_tobj_i32 = NULL;

/* Properties */
enum {
    FUNC_NEW_STR,
    FUNC_BUILD_STR,
	FUNC_PRINT_I32,
	FUNC_PRINT_TOBJ_I32,
    FUNC_INT,
    FUNC_OBJ_INT,
    PROP_ANY,
    PROP_TEXT,
	NUM_PROPERTIES
};

unsigned int
test_object_get_type (void)
{
	static unsigned int type = 0;
	if (!type) {
		AZClass *klass = az_register_type (&type, (const unsigned char *) "TestObject", AZ_TYPE_ACTIVE_OBJECT, sizeof (TestObjectClass), sizeof (TestObject), 0,
            0, NUM_PROPERTIES,
			(void (*) (AZClass *)) test_object_class_init,
			NULL,
			(void (*) (const AZImplementation *, void *)) test_object_finalize);
	}
	return type;
}

static int64_t
test_object_to_string(const AZImplementation *impl, void *inst, uint8_t *d, uint64_t d_len)
{
    TestObject *tobj = (TestObject *) inst;
    if (!tobj->text) return arikkei_strncpy(d, d_len, (const uint8_t *) "null");
    return arikkei_strncpy(d, d_len, tobj->text->str);
}

static void
test_object_finalize(const TestObjectClass *klass, TestObject *tobj)
{
	if (tobj->text) az_string_unref(tobj->text);
}

static TestObject *
test_object_new_str (AZString *key)
{
	TestObject *tobj = (TestObject *) az_object_new(TYPE_TESTOBJ);
    tobj->text = key;
    az_string_ref(key);
    return tobj;
}

static TestObject *
test_object_build_str (AZString *key)
{
	TestObject *tobj = (TestObject *) az_object_new(TYPE_TESTOBJ);
    tobj->text = az_string_concat(az_string_new((const uint8_t *) "built: "), key);
    az_string_ref(key);
    return tobj;
}

static int32_t
test_object_func_int(int32_t val)
{
    return 1000;
}

static int32_t
test_object_func_obj_str(TestObject *tobj, AZString *str)
{
    return 1001;
}

static void
test_object_class_init (TestObjectClass *klass)
{
    sig_i32 = az_function_signature_new_va(0, AZ_TYPE_INT32, 1, AZ_TYPE_INT32);
    sig_tobj_i32 = az_function_signature_new_va(0, AZ_TYPE_INT32, 2, TYPE_TESTOBJ, AZ_TYPE_INT32);
	/* Properties */
	az_class_define_static_method_native_va ((AZClass *) klass, FUNC_NEW_STR, (const unsigned char *) "new", (void (*)()) test_object_new_str, TYPE_TESTOBJ, 1, AZ_TYPE_STRING);
	az_class_define_static_method_native_va ((AZClass *) klass, FUNC_BUILD_STR, (const unsigned char *) "build", (void (*)()) test_object_build_str, TYPE_TESTOBJ, 1, AZ_TYPE_STRING);
	az_class_define_property_packed ((AZClass *) klass, FUNC_PRINT_I32, (const unsigned char *) "print_i32", sig_i32->sig_type,
        0, AZ_FIELD_INSTANCE, AZ_FIELD_WRITE_PACKED, ARIKKEI_OFFSET(TestObject,onPrint1));
	az_class_define_property_packed ((AZClass *) klass, FUNC_PRINT_TOBJ_I32, (const unsigned char *) "print_tobj_i32", sig_tobj_i32->sig_type,
        0, AZ_FIELD_INSTANCE, AZ_FIELD_WRITE_PACKED, ARIKKEI_OFFSET(TestObject,onPrint2));
	az_class_define_static_method_native_va((AZClass *) klass, FUNC_INT, (const unsigned char *) "func", (void (*)()) test_object_func_int, AZ_TYPE_INT32, 1, AZ_TYPE_INT32);
	az_class_define_static_method_native_va((AZClass *) klass, FUNC_OBJ_INT, (const unsigned char *) "func", (void (*)()) test_object_func_obj_str, AZ_TYPE_INT32, 2, TYPE_TESTOBJ, AZ_TYPE_STRING);
    az_class_define_property_packed((AZClass *) klass, PROP_ANY, (const uint8_t *) "prop", AZ_TYPE_ANY, 0, AZ_FIELD_INSTANCE, AZ_FIELD_WRITE_PACKED, ARIKKEI_OFFSET(TestObject, prop));
    az_class_define_property_value((AZClass *) klass, PROP_TEXT, (const uint8_t *) "text", AZ_TYPE_STRING, 0, AZ_FIELD_INSTANCE, AZ_FIELD_WRITE_VALUE, ARIKKEI_OFFSET(TestObject, text));
    ((AZClass *) klass)->to_string = test_object_to_string;
}
