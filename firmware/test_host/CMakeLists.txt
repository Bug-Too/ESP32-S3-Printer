# Host tests for firmware/components/bridge_core.
#
# bridge_core is plain C with no ESP-IDF includes, so these run on a PC:
#   cmake -S firmware/test_host -B build/test_host
#   cmake --build build/test_host
#   ctest --test-dir build/test_host --output-on-failure
cmake_minimum_required(VERSION 3.16)
project(bridge_core_host_tests C)

enable_testing()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../components/bridge_core)
file(GLOB CORE_SRCS CONFIGURE_DEPENDS ${CORE_DIR}/*.c)
file(GLOB TEST_SRCS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/test_*.c)

set(SANITIZE -fsanitize=address,undefined -fno-sanitize-recover=all)

foreach(test_src ${TEST_SRCS})
    get_filename_component(test_name ${test_src} NAME_WE)
    add_executable(${test_name} ${test_src} ${CORE_SRCS})
    target_include_directories(${test_name} PRIVATE ${CORE_DIR}/include)
    target_compile_options(${test_name} PRIVATE -Wall -Wextra -Werror -g ${SANITIZE})
    target_link_options(${test_name} PRIVATE ${SANITIZE})
    add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()
