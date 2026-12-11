#define __AZO_COLLECTIONS_C__

#include <az/value.h>
#include <az/io/os-output-stream.h>

#include <azo/context.h>

#include "unity/unity.h"
#include "test.h"

static AZOContext *globals = NULL;

/*
 * Container tests: generic type expressions, typed collections built from literals
 * (the 'as' cast), parametrized construction, collection inheritance and HashSet.
 */
void
test_collections(void)
{
	az_init();
	globals = azo_context_new();
	azo_context_define_basic_types(globals);

	AZOSOutputStream *ostream = az_os_output_stream_new(stderr);

    const AZImplementation *arg_impls[16];
	const AZValue *arg_vals[16];
    AZValue vals[16];
    arg_impls[0] = AZ_IMPL_FROM_TYPE(AZ_TYPE_OS_OUTPUT_STREAM);
    az_value_set_raw(AZ_IMPL_FROM_TYPE(AZ_TYPE_OS_OUTPUT_STREAM), &vals[0], ostream);
    arg_vals[0] = &vals[0];
	const char *arg_names[] = {"ofs"};

	fprintf(stderr, ">>> block 1: generic type expressions\n");
	/* Generic type expressions (language.txt: Type_expression) resolve to signature types */
	{
		const AZImplementation *ret_impl;
		AZValue ret_val;
		/* array<int32> (1 param) resolves */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "array<int32> a; return 1;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(1, ret_val.int32_v);
		/* array shorthand int32[] is array<int32> */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "int32[] a; return 2;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(2, ret_val.int32_v);
		/* map<K,V> (2 params) resolves */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.map<string, any> m; return 3;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(3, ret_val.int32_v);
		/* nested generics (the '>>' is split into two closers) */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.map<string, array<int32>> m; return 4;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(4, ret_val.int32_v);
		/* array of map, via the shorthand following type arguments */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.map<string, int32>[] a; return 5;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(5, ret_val.int32_v);
		/* wrong arity is a compile error (map needs two type arguments) */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.map<int32> m; return 0;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) != 0);
		/* non-generic head given type arguments is a compile error */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "int32<int32> a; return 0;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) != 0);
	}

	/* Typed collection built by casting a literal with 'as' - the literal + cast is
	 * fused into a typed creation, so the value carries the element/value type */
	{
		const AZImplementation *ret_impl;
		AZValue ret_val;
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "array<int32> a = {1,2,3} as array<int32>; return a[0];", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(1, ret_val.int32_v);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "array<int8> a = {1,2,3} as array<int8>; return a[2];", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(3, ret_val.int32_v);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "int8[] a = {4,5,6} as int8[]; return a[1];", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(5, ret_val.int32_v);
		/* typed map: key and value types */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.map<string,int8> m = {\"a\":1, \"b\":2} as az.map<string,int8>; return m[\"a\"];", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(1, ret_val.int32_v);
		/* elements must convert exactly: magnitude overflow and rounding throw */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "array<int8> a = {1,300} as array<int8>; return 0;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(globals->az_ctx.exc.type != AZ_EXCEPTION_NONE);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "array<int8> a = {1,2.5} as array<int8>; return 0;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(globals->az_ctx.exc.type != AZ_EXCEPTION_NONE);
		/* the exact rule is only for literal construction */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "int16[] a = {1,2,3.14} as int16[]; return 0;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(globals->az_ctx.exc.type != AZ_EXCEPTION_NONE);
		/* element assignment converts like a typed variable (int16 b = 3.14), not exact */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "int16[] a = {0} as int16[]; a[0] = 3.14; return a[0];", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(3, ret_val.int32_v);
		/* a map literal cast to a plain interface target: map<K,V> as map/collection
		 * defaults the missing type arguments to any */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.map<any,any> m = {1:2} as az.map; if (m is az.map) return 1; return 0;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(1, ret_val.int32_v);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.collection<int32> c = {1:2} as az.collection<int32>; if (c is az.collection<int32>) return 1; return 0;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(1, ret_val.int32_v);
		/* an array literal cast to set<...>/collection<...> targets */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.set<int32> s = {1,2,3} as az.set<int32>; if (s.contains(2)) return 1; return 0;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(1, ret_val.int32_v);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.set<any> s = {1,2,3} as az.set; return (int32) s.size;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(3, ret_val.int32_v);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "array<int32> a = {1,2,3} as az.collection<int32>; return a[2];", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(3, ret_val.int32_v);
	}

	/* Parametrized new + method lookup by instance type (hidden-receiver 'new') */
	{
		const AZImplementation *ret_impl;
		AZValue ret_val;
		/* typed assignment: the ArrayList<int32> is viewed as az.list<int32> */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.list<int32> l = new az.ArrayList<int32>(10); return 1;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(1, ret_val.int32_v);
		/* method lookup by instance type: insert/get specialize to (int64, elem)/elem.
		 * new az.ArrayList<int32>(10) is size 0 (10 = reserved capacity), so insert to grow */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.list<int32> l = new az.ArrayList<int32>(10); l.insert(0, 5); return l.get(0);", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(5, ret_val.int32_v);
	}

	/* Collection inheritance: map<K,V> is-a collection<V>, not a set, not collection<other>.
	 * Negation is expressed as a reversed if - there is no 'is not' operator. */
	{
		const AZImplementation *ret_impl;
		AZValue ret_val;
		/* map<string,int32> is collection<int32> */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__);
		const char *code =
			"az.map<string,int32> m = {:} as az.map<string,int32>;"
			"ofs.printLn(\"m: \", m);"
			"return m is az.collection<int32>;";
		print_code = 0;
		TEST_ASSERT(test_program(globals, code, 1, arg_names, arg_impls, arg_vals, AZ_TYPE_BOOLEAN, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); if (ret_val.int32_v == 0) { fprintf(stderr, "ERROR: m is az.collection<int32> returned false (expected true)\n"); } TEST_ASSERT_EQUAL_INT(1, ret_val.int32_v);
		print_code = 0;
		/* map<string,int32> is collection */
		/* TODO: fix this test - should m is az.collection be true? */
		/* fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.map<string,int32> m = {:} as az.map<string,int32>; if (m is az.collection) return 1; return 0;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(1, ret_val.int32_v); */
		/* map<string,int32> is not set<int32> */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.map<string,int32> m = {:} as az.map<string,int32>; if (m is az.set<int32>) return 0; return 1;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(1, ret_val.int32_v);
		/* map<string,int32> is not collection<uint32> (value type differs) */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.map<string,int32> m = {:} as az.map<string,int32>; if (m is az.collection<uint32>) return 0; return 1;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(1, ret_val.int32_v);
		/* a set is also a collection */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.set<int32> s = new az.HashSet<int32>(10); if (s is az.collection<int32>) return 1; return 0;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(1, ret_val.int32_v);
	}

	/* HashSet: collection<T> provides size/contains, set<T> provides add/remove */
	{
		const AZImplementation *ret_impl;
		AZValue ret_val;
		/* add + contains */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.set<int32> s = new az.HashSet<int32>(10); s.add(5); if (s.contains(5)) return 1; return 0;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(1, ret_val.int32_v);
		/* remove drops the element */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.set<int32> s = new az.HashSet<int32>(10); s.add(5); s.remove(5); if (s.contains(5)) return 0; return 1;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(1, ret_val.int32_v);
		/* size counts the elements */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.set<int32> s = new az.HashSet<int32>(10); s.add(5); s.add(7); if (s.size == 2) return 1; return 0;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(1, ret_val.int32_v);
		/* duplicate add does not grow */
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT(test_program(globals, "az.set<int32> s = new az.HashSet<int32>(10); s.add(5); s.add(5); if (s.size == 1) return 1; return 0;", 0, NULL, NULL, NULL, AZ_TYPE_INT32, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(1, ret_val.int32_v);
	}

	/* Miscellaneous more complex tests */
	{
		const char *program = 
		"string[] all = {\"hat\", \"shirt\", \"pants\", \"shoes\"} as string[];\n"
		"function wearsAny = (string[] coll) boolean => {\n"
  		"  for (uint32 i = 0; i < coll.length; i++) {\n"
    		"    if (all.contains(coll[i])) return true;\n"
  		"  }\n"
  		"  return false;"
		"};\n"
		"string[] myClothes = {\"hat\", \"gloves\"} as string[];\n"
		"if (wearsAny(myClothes)) return true; else return false;\n";
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__);
		const AZImplementation *ret_impl;
		AZValue ret_val;
		print_tree = 0;
		TEST_ASSERT(test_program(globals, program, 0, NULL, NULL, NULL, AZ_TYPE_BOOLEAN, &ret_impl, &ret_val) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(1, ret_val.boolean_v);
	}
	/* The specialized generic name form of a typed argument (az.list<string> coll) */
	{
		const char *program =
		"string[] all = {\"hat\", \"shirt\", \"pants\", \"shoes\"} as string[];\n"
		"function wearsAny = (az.list<string> coll) boolean => {\n"
		"  for (uint32 i = 0; i < coll.length; i++) {\n"
		"    if (all.contains(coll[i])) return true;\n"
		"  }\n"
		"  return false;"
		"};\n"
		"az.list<string> myClothes = {\"hat\", \"gloves\"} as az.list<string>;\n"
		"if (wearsAny(myClothes)) return true; else return false;\n";
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__);
		const AZImplementation *ret_impl2;
		AZValue ret_val2;
		print_tree = 0;
		TEST_ASSERT(test_program(globals, program, 0, NULL, NULL, NULL, AZ_TYPE_BOOLEAN, &ret_impl2, &ret_val2) == 0);
		fprintf(stderr, ">>> assert at collections.c:%d\n", __LINE__); TEST_ASSERT_EQUAL_INT(1, ret_val2.boolean_v);
	}
	azo_context_delete(globals);
}
