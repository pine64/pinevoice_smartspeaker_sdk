# Host build of the esphome_api component for unit and integration tests.
# Uses the SDK's own mbedtls 2.28.1 sources so the crypto path matches the
# firmware. Run from the component's test/host directory:
#
#   cmake -B build && cmake --build build && ctest --test-dir build
cmake_minimum_required(VERSION 3.16)
project(esphome_api_host C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wall -Wextra -Wno-unused-parameter -g -O1 -fsanitize=address,undefined")
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -fsanitize=address,undefined")

set(COMP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../..)
set(SDK_DIR ${COMP_DIR}/../..)
set(MBEDTLS_DIR ${SDK_DIR}/components/mbedtls/mbedtls2.28.1)

add_library(mbedtls_min STATIC
	${MBEDTLS_DIR}/library/base64.c
	${MBEDTLS_DIR}/library/bignum.c
	${MBEDTLS_DIR}/library/chacha20.c
	${MBEDTLS_DIR}/library/chachapoly.c
	${MBEDTLS_DIR}/library/constant_time.c
	${MBEDTLS_DIR}/library/ecp.c
	${MBEDTLS_DIR}/library/ecp_curves.c
	${MBEDTLS_DIR}/library/error.c
	${MBEDTLS_DIR}/library/hkdf.c
	${MBEDTLS_DIR}/library/md.c
	${MBEDTLS_DIR}/library/platform.c
	${MBEDTLS_DIR}/library/platform_util.c
	${MBEDTLS_DIR}/library/poly1305.c
	${MBEDTLS_DIR}/library/sha256.c
)
target_include_directories(mbedtls_min PUBLIC ${MBEDTLS_DIR}/include ${MBEDTLS_DIR}/library)
target_compile_definitions(mbedtls_min PUBLIC MBEDTLS_CONFIG_FILE="${CMAKE_CURRENT_SOURCE_DIR}/mbedtls_host_config.h")
target_compile_options(mbedtls_min PRIVATE -Wno-unused-function -Wno-unused-but-set-variable -fno-sanitize=all)

file(GLOB EA_SOURCES ${COMP_DIR}/src/*.c)
add_library(esphome_api STATIC ${EA_SOURCES} ${COMP_DIR}/port/posix/port_posix.c)
target_include_directories(esphome_api PUBLIC ${COMP_DIR}/include)
target_link_libraries(esphome_api PUBLIC mbedtls_min pthread)

enable_testing()

add_executable(test_pb test_pb.c)
target_link_libraries(test_pb esphome_api)
add_test(NAME pb COMMAND test_pb)

add_executable(test_noise test_noise.c)
target_link_libraries(test_noise esphome_api)
add_test(NAME noise COMMAND test_noise)

add_executable(server_main server_main.c)
target_link_libraries(server_main esphome_api)
