# Host build of voice_dsp against the system libspeexdsp (float build; the
# firmware links the SDK's fixed point build, the API is identical).
#
#   cmake -B build && cmake --build build && ctest --test-dir build
cmake_minimum_required(VERSION 3.16)
project(voice_dsp_host C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wall -Wextra -g -O1 -fsanitize=address,undefined")
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -fsanitize=address,undefined")

find_package(PkgConfig REQUIRED)
pkg_check_modules(SPEEXDSP REQUIRED speexdsp)

set(COMP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../..)

add_library(voice_dsp STATIC ${COMP_DIR}/src/voice_dsp.c)
target_include_directories(voice_dsp PUBLIC ${COMP_DIR}/include ${SPEEXDSP_INCLUDE_DIRS})
target_link_libraries(voice_dsp PUBLIC ${SPEEXDSP_LIBRARIES} m)

enable_testing()
add_executable(test_dsp test_dsp.c)
target_link_libraries(test_dsp voice_dsp)
add_test(NAME dsp COMMAND test_dsp)
