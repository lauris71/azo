set(CMAKE_BUILD_TYPE Debug)

include(CMakePrintHelpers)

cmake_print_variables(CMAKE_SOURCE_DIR)
cmake_print_variables(PROJECT_SOURCE_DIR)

find_library(MATH_LIBRARY m)

add_executable(azo_test
    unity/unity.c
    test.c
    test_tokenizer.c
    test_parser.c
    test_resolver.c
    test_calculate.c
    test_calculate_binary.c
    test_function.c
    test_stack.c
    collections.c
)

target_compile_definitions(azo_test PRIVATE UNITY_INCLUDE_DOUBLE)
target_include_directories(azo_test PRIVATE ${CMAKE_SOURCE_DIR} ..)
target_compile_definitions(azo_test PRIVATE HAS_DEBUG_KEYWORD)

# The arikkei and az targets (drop-in, added by the top-level CMakeLists) resolves the
# library location, name (libarikkei/libarikkeid. libaz/libazd) and per-config subdirectory
target_link_libraries(azo_test PRIVATE az azo arikkei)

add_executable(azo_console
    azo-console.c
)

target_include_directories(azo_console PRIVATE ${CMAKE_SOURCE_DIR} ..)
target_link_libraries(azo_console PRIVATE az azo arikkei)

if(MATH_LIBRARY)
    target_link_libraries(azo_test PRIVATE ${MATH_LIBRARY})
endif()

add_test(NAME tokenizer COMMAND azo_test tokenizer)
add_test(NAME parser COMMAND azo_test parser)
add_test(NAME resolver COMMAND azo_test resolver)
add_test(NAME compile COMMAND azo_test compile)
add_test(NAME language COMMAND azo_test language)
add_test(NAME assign COMMAND azo_test assign)
add_test(NAME comparison COMMAND azo_test comparison)
add_test(NAME cycles COMMAND azo_test cycles)
add_test(NAME function COMMAND azo_test function)
add_test(NAME calculate COMMAND azo_test calculate)
add_test(NAME calculate_binary COMMAND azo_test calculate_binary)
add_test(NAME stack COMMAND azo_test stack)
