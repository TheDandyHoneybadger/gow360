# Persona 3 FES on the Xbox 360: big-endian build of the decomp's EE core. See README.md.
#   cmake -B build -DP3FES_DECOMP=<checkout> [-DCMAKE_TOOLCHAIN_FILE=cmake/ppc-linux.cmake]
cmake_minimum_required(VERSION 3.22)
project(p3fes360 CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(P3FES_DECOMP "" CACHE PATH "your checkout of P3FES-Decompilation")
if(NOT EXISTS "${P3FES_DECOMP}/recomp/include/p3fes_recomp_rt.h")
  message(FATAL_ERROR "set -DP3FES_DECOMP=<checkout of P3FES-Decompilation>")
endif()
get_filename_component(D "${P3FES_DECOMP}" ABSOLUTE)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(BE ${CMAKE_BINARY_DIR}/be)
execute_process(COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/prepare.py --decomp ${D} --out ${BE}
                COMMAND_ERROR_IS_FATAL ANY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS prepare.py overlay/p3fes/ee_types.h)

# The adapted headers first, then the decomp's own. The FPU model works on exact bits, so no contraction to fmadd.
add_library(p3_common INTERFACE)
target_include_directories(p3_common INTERFACE ${BE} ${D}/runtime/include ${D}/recomp/include ${D}/runtime/rt/include
                                               ${D}/runtime/rt ${CMAKE_SOURCE_DIR}/compat)
target_compile_definitions(p3_common INTERFACE P3FES_EE_MMI_USE_SSE2=0)
target_compile_options(p3_common INTERFACE -fno-strict-aliasing -ffp-contract=off -Wall -Wno-unknown-pragmas)

add_library(p3_core STATIC
  ${D}/runtime/src/ee_memory.cpp ${D}/runtime/rt/rt_hooks.cpp ${D}/runtime/rt/rt_core.cpp
  ${BE}/rt/rt_mem.cpp ${D}/runtime/rt/rt_mmi.cpp ${D}/runtime/rt/rt_fpu.cpp ${D}/runtime/rt/rt_vu0.cpp
  compat/pinned_heap.cpp)
target_link_libraries(p3_core PUBLIC p3_common)

# The game's functions. Unused ones are not dropped here: this target is also the measure of the code's size.
file(GLOB_RECURSE GAME ${D}/game/src/*.cpp)
add_library(p3_game STATIC EXCLUDE_FROM_ALL ${GAME})
target_include_directories(p3_game PRIVATE ${D}/game/include)
target_compile_options(p3_game PRIVATE -Os -w -ffunction-sections)
target_link_libraries(p3_game PUBLIC p3_common)

enable_testing()
function(p3_test name)
  add_executable(${name} ${ARGN})
  target_include_directories(${name} PRIVATE ${D}/tests/vendor ${D}/tests/rt ${D}/tests/ee)
  target_compile_definitions(${name} PRIVATE P3FES_REPO_DIR="${D}" P3FES_EXTRACTED_DIR="${D}/extracted"
    P3FES_RECOMP_RT_HEADER="${D}/recomp/include/p3fes_recomp_rt.h")
  target_link_libraries(${name} PRIVATE p3_core)
  add_test(NAME ${name} COMMAND ${name})
endfunction()
set(T ${D}/tests)
p3_test(ee_tests ${T}/test_main.cpp ${T}/test_ee_types.cpp ${T}/test_ee_memory.cpp ${T}/test_ee_context.cpp
  ${T}/ee/test_hilo.cpp ${T}/ee/test_mmi.cpp ${T}/ee/test_mmi_paths.cpp ${T}/ee/test_fpu.cpp ${T}/ee/test_vu0.cpp)
p3_test(core_tests ${T}/rt/test_main.cpp ${BE}/tests/test_core.cpp ${T}/ee/test_cop0.cpp)
p3_test(vector_tests ${T}/test_main.cpp ${T}/ee/test_pcsx2_vectors.cpp)
p3_test(rt_tests ${T}/rt/test_main.cpp ${T}/rt/test_rt_core.cpp ${BE}/tests/test_rt_mem.cpp ${T}/rt/test_rt_hooks.cpp
  ${T}/rt/test_rt_units.cpp ${T}/rt/test_rt_coverage.cpp)
p3_test(guest_bytes_test tests/guest_bytes.cpp)
