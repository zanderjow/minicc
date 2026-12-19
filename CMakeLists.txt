cmake_minimum_required(VERSION 3.16)
project(minicc VERSION 0.3.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(minicc_core STATIC
    src/ast.cpp
    src/bytecode.cpp
    src/compiler.cpp
    src/diagnostic.cpp
    src/token.cpp
    src/lexer.cpp
    src/parser.cpp
    src/sema.cpp
    src/interpreter.cpp
    src/vm.cpp
)

target_include_directories(minicc_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

if(MSVC)
    target_compile_options(minicc_core PUBLIC /W4 /permissive- /utf-8)
else()
    target_compile_options(minicc_core PUBLIC -Wall -Wextra)
endif()

add_executable(minicc src/main.cpp)
target_link_libraries(minicc PRIVATE minicc_core)

include(CTest)
if(BUILD_TESTING)
    add_executable(minicc_tests tests/minicc_tests.cpp)
    target_link_libraries(minicc_tests PRIVATE minicc_core)

    add_test(NAME minicc_lexer COMMAND minicc_tests lexer)
    add_test(NAME minicc_parser COMMAND minicc_tests parser)
    add_test(NAME minicc_sema COMMAND minicc_tests sema)
    add_test(NAME minicc_interpreter COMMAND minicc_tests interpreter)
    add_test(NAME minicc_vm COMMAND minicc_tests vm)
    add_test(NAME minicc_errors COMMAND minicc_tests errors)
endif()
