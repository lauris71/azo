#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <az/value.h>
#include <azo/context.h>

static void run_test(AZOContext *ctx, const char *code, const char *desc) {
    printf("Test: %s\n", desc);
    printf("  Code: %s\n", code);
    
    azo_context_clear_exception(ctx);
    if (azo_context_eval(ctx, code, NULL) != 0) {
        printf("  FAILED with exception: %s\n", ctx->az_ctx.exc.name);
    } else {
        printf("  OK\n");
    }
    printf("\n");
}

int main() {
    az_init();
    AZOContext *ctx = azo_context_new();
    azo_context_define_basic_types(ctx);
    
    printf("=== Testing 'is' operator with signatured types ===\n\n");
    
    // Test 1: Basic primitive type (should work)
    run_test(ctx, "int32 x = 5; return x is int32;", "int32 is int32 (primitive)");
    
    // Test 2: array<int32> variable with array literal
    run_test(ctx, "array<int32> a = {1,2,3} as array<int32>; return a is array<int32>;", "array<int32> is array<int32>");
    
    // Test 3: map<string,int32> variable with map literal  
    run_test(ctx, "az.map<string,int32> m = {:} as az.map<string,int32>; return m is az.map<string,int32>;", "map<string,int32> is map<string,int32>");
    
    // Test 4: map<string,int32> is collection<int32> (should be true)
    run_test(ctx, "az.map<string,int32> m = {:} as az.map<string,int32>; return m is az.collection<int32>;", "map<string,int32> is collection<int32>");
    
    // Test 5: map<string,int32> is collection (raw interface, no params)
    run_test(ctx, "az.map<string,int32> m = {:} as az.map<string,int32>; return m is az.collection;", "map<string,int32> is collection (raw interface)");
    
    // Test 6: int32[] (array shorthand)  
    run_test(ctx, "int32[] a = {1,2,3} as int32[]; return a is array<int32>;", "int32[] is array<int32>");
    
    // Test 7: Check concrete type relationship
    run_test(ctx, "az.HashMap<string,int32> hm = new az.HashMap<string,int32>(4); return hm is az.collection<int32>;", "HashMap<string,int32> is collection<int32>");
    
    // Test 8: Verify signature resolution
    run_test(ctx, "az.collection<int32> c = {:} as az.map<string,int32>; return 1;", "Assignment: map<string,int32> to collection<int32> (should work)");
    
    // Test 9: implements operator test
    run_test(ctx, "az.map<string,int32> m = {:} as az.map<string,int32>; return m implements az.collection<int32>;", "map<string,int32> implements collection<int32>");
    
    // Test 10: Negative test - wrong type param
    run_test(ctx, "az.map<string,int32> m = {:} as az.map<string,int32>; if (m is az.collection<uint32>) return 0; return 1;", "map<string,int32> is NOT collection<uint32> (negation)");
    
    azo_context_delete(ctx);
    return 0;
}