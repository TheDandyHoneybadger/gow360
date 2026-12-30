# Persona 3 FES on the Xbox 360: big-endian build of the decomp's EE core. See README.md.
#   cmake -B build -DP3FES_DECOMP=<checkout> [-DCMAKE_TOOLCHAIN_FILE=cmake/ppc-linux.cmake]
cmake_minimum_required(VERSION 3.22)
project(p3fes360 C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(SHARED ${CMAKE_SOURCE_DIR}/runtime)  # what it shares with gow360: inside in the ready zip, beside in the repository
if(NOT EXISTS ${SHARED}/rt_fiber.c)
  get_filename_component(SHARED ${CMAKE_SOURCE_DIR}/../runtime ABSOLUTE)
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
# An adapted header that is new takes the place of the decomp's, which ninja cannot know: what is built is out of date.
file(GLOB_RECURSE ADAPTED RELATIVE ${BE} ${BE}/*.h)
if((DEFINED ADAPTED_HEADERS OR EXISTS ${CMAKE_BINARY_DIR}/.ninja_log) AND NOT ADAPTED_HEADERS STREQUAL ADAPTED)
  message(STATUS "the set of adapted headers changed: everything is built again")
  file(GLOB BUILT ${CMAKE_BINARY_DIR}/CMakeFiles/*.dir)
  file(REMOVE_RECURSE ${BUILT})
endif()
set(ADAPTED_HEADERS "${ADAPTED}" CACHE INTERNAL "the headers prepare.py adapted last time")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  prepare.py overlay/p3fes/ee_types.h overlay/p3fes360/words.h overlay/p3fes360/place.h overlay/p3fes360/draws.h overlay/p3fes360/compose.h overlay/p3fes360/spans.inc
  overlay/p3fes360/unpack.h overlay/p3fes360/skin.h overlay/p3fes360/bust_up.h overlay/p3fes360/registers.h overlay/p3fes360/own.h overlay/p3fes360/disc_async.h overlay/p3fes360/flat.h)

# The adapted headers first, then the decomp's own. The FPU model works on exact bits, so no contraction to fmadd.
include_directories(BEFORE ${BE})  # before any directory a target adds itself
add_library(p3_common INTERFACE)
target_include_directories(p3_common INTERFACE ${BE} ${D}/runtime/include ${D}/recomp/include ${D}/runtime/rt/include
                                               ${D}/runtime/rt ${CMAKE_SOURCE_DIR}/compat ${CMAKE_SOURCE_DIR})
target_compile_definitions(p3_common INTERFACE P3FES_EE_MMI_USE_SSE2=0)
target_compile_options(p3_common INTERFACE -fno-strict-aliasing -ffp-contract=off -Wall -Wno-unknown-pragmas
  $<$<COMPILE_LANGUAGE:CXX>:-include${CMAKE_SOURCE_DIR}/compat/crt.h>)

add_library(p3_core STATIC
  ${D}/runtime/src/ee_memory.cpp ${D}/runtime/rt/rt_hooks.cpp ${D}/runtime/rt/rt_core.cpp
  ${BE}/rt/rt_mem.cpp ${D}/runtime/rt/rt_mmi.cpp ${D}/runtime/rt/rt_fpu.cpp ${BE}/rt/rt_vu0.cpp
  compat/vu0.cpp compat/skin.cpp
  compat/pinned_heap.cpp)
target_link_libraries(p3_core PUBLIC p3_common)

# The EE kernel, on this repository's fibers.
set(K ${D}/runtime/hle/kernel)
if(XSDK)
  target_sources(p3_core PRIVATE compat/xenon_tls.cpp)
  target_compile_definitions(p3_common INTERFACE P3FES360_XENON=1)
  # A word of zeros after each function, where Xenia stops reading it, and more for Xenia's sake. The hash has all compiled
  # anew when the script changes.
  file(SHA1 ${CMAKE_SOURCE_DIR}/cmake/ends.py ENDS)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS cmake/ends.py)
  target_compile_definitions(p3_common INTERFACE P3FES360_ENDS=${ENDS})
  target_compile_options(p3_common INTERFACE "SHELL:-wrapper \"${Python3_EXECUTABLE},${CMAKE_SOURCE_DIR}/cmake/ends.py\"")
  target_link_options(p3_core INTERFACE -Wl,-u,p3fes360_thread_exit_order)
endif()
add_library(p3_kernel STATIC
  ${BE}/kernel/bus_timebase.cpp ${BE}/kernel/intc_timers.cpp ${BE}/kernel/interrupts.cpp ${BE}/kernel/syscalls.cpp ${BE}/kernel/kernel.cpp
  ${BE}/kernel/dmac.cpp ${BE}/kernel/scheduler.cpp ${D}/runtime/native/kernel/native_kernel.cpp
  compat/kernel_fibers.cpp ${SHARED}/rt_fiber.c)
target_include_directories(p3_kernel BEFORE PUBLIC ${BE}/kernel ${D}/runtime/native/kernel PRIVATE ${SHARED})
if(CMAKE_SYSTEM_PROCESSOR STREQUAL "ppc")
  set_source_files_properties(${SHARED}/rt_fiber.c PROPERTIES COMPILE_DEFINITIONS RT_FIBER_PPC_ASM)
endif()
target_link_libraries(p3_kernel PUBLIC p3_core)

# Disc, IOP and memory card. The mods overlay stays out.
set(H ${D}/runtime/hle)
add_library(p3_disc STATIC
  compat/host_file.cpp compat/disc_async.cpp ${H}/iso9660.cpp ${H}/disc_source.cpp ${H}/iso_file_source.cpp ${H}/extracted_volumes_source.cpp
  ${H}/cdvd.cpp ${H}/read_log.cpp)
target_include_directories(p3_disc PUBLIC ${H})
target_link_libraries(p3_disc PUBLIC p3_core)

set(I ${H}/sif/iop)
add_library(p3_iop STATIC
  ${H}/sif/sif.cpp ${I}/iop_core.cpp ${I}/srv_system.cpp ${BE}/sif/iop/srv_cdvdfsv.cpp ${I}/srv_padman.cpp ${I}/srv_dbcman.cpp
  ${I}/srv_sdr.cpp ${I}/mc_mc2s1.cpp ${I}/iop_state.cpp ${BE}/sif/iop/srv_adxi.cpp ${BE}/sif/iop/r3000.cpp
  ${BE}/sif/iop/irx_loader.cpp ${BE}/sif/iop/libsd_hle.cpp ${BE}/sif/iop/iop_kernel_hle.cpp
  ${H}/memcard/ecc.cpp ${H}/memcard/card.cpp ${H}/memcard/fs.cpp ${H}/memcard/source.cpp
  ${D}/runtime/audio/audio_sink.cpp ${BE}/audio/wav.cpp ${D}/runtime/audio/adx_decoder.cpp
  ${D}/runtime/audio/host_audio.cpp ${D}/runtime/audio/spu2_voice.cpp
  ${D}/runtime/formats/formats.cpp ${D}/runtime/formats/adx.cpp)
target_include_directories(p3_iop PUBLIC ${H}/sif/include ${H}/memcard/include ${I})
target_link_libraries(p3_iop PUBLIC p3_disc)

# GS (software rasteriser), GIF, VIF1, VU1 (interpreter) and IPU.
set(G ${D}/runtime/gs)
set(V ${D}/runtime/vu1)
add_library(p3_gs STATIC
  ${BE}/gs/gs_mem.cpp ${BE}/gs/gs_core.cpp ${BE}/gs/gs_raster.cpp ${BE}/gs/gs_stream.cpp ${BE}/gs/vif1.cpp
  ${BE}/gs/gs_pipeline.cpp ${G}/gs_raster_ref.cpp ${G}/gs_priv.cpp ${G}/gs_output.cpp ${G}/gif.cpp ${G}/gs_system.cpp
  ${G}/gs_state.cpp ${G}/gs_selftest.cpp ${G}/gs_ops.cpp
  ${V}/vu1_decode.cpp ${V}/vu1_qtiming.cpp compat/draws.cpp compat/compose.cpp compat/meshes.cpp compat/vu1/again.cpp compat/vu1/ahead.cpp ${BE}/vu1/vu1_interp.cpp ${BE}/vu1/vu1_aot.cpp
  ${BE}/vu1/vu1_profile.cpp)
target_include_directories(p3_gs PUBLIC ${G} ${V})

# VU1's programs, translated to C++ ahead of time by the decomp's generator. They are the game's, so they come from your
# disc: the decomp's tools/ours/vu1/vu1_dump.py writes them. Without them the interpreter runs everything.
set(P3FES_VU1_DUMPS "" CACHE PATH "the dumps of the VU1 programs")
include_directories(BEFORE compat/vu1)
find_program(P3_HOST_CXX NAMES g++ c++ clang++ NO_CMAKE_FIND_ROOT_PATH)
set(AOTGEN ${CMAKE_BINARY_DIR}/vu1_aotgen)
set(DECODE ${V}/vu1_decode.cpp ${V}/vu1_qtiming.cpp)
set(P3_TOOL_HEADERS ${CMAKE_SOURCE_DIR}/compat/vu1/generator.h)
macro(p3_host_tool out)  # runs on this machine, whatever it builds for
  add_custom_command(OUTPUT ${out} DEPENDS ${ARGN} ${P3_TOOL_HEADERS} VERBATIM
    COMMAND ${P3_HOST_CXX} -std=c++20 -O1 -w -I ${D}/runtime/include -I ${V} -I ${CMAKE_SOURCE_DIR}/compat -o ${out} ${ARGN})
endmacro()
p3_host_tool(${AOTGEN} ${BE}/vu1/vu1_aotgen.cpp ${DECODE})
set(VU1_COMPILED ${V}/vu1_aot_none.cpp)
# On the console a function has to leave v14 and up and r14 and up as they were, and each block of a program would save
# and load up to 35 registers for it. These files may lose them; their only caller saves them all once (prepare.py: P3FES360_VECTORS_LOST).
set(VU1_OPTIONS -O2 -w)
if(XSDK)
  list(APPEND VU1_OPTIONS -fno-tree-vectorize -fno-tree-slp-vectorize)
  foreach(R RANGE 14 31)
    list(APPEND VU1_OPTIONS -fcall-used-v${R})
  endforeach()
  foreach(R RANGE 14 30)
    list(APPEND VU1_OPTIONS -fcall-used-r${R})
  endforeach()
endif()
if(P3FES_VU1_DUMPS)
  file(GLOB DUMPS CONFIGURE_DEPENDS ${P3FES_VU1_DUMPS}/*.bin)
  if(NOT DUMPS)
    message(FATAL_ERROR "no VU1 programs in ${P3FES_VU1_DUMPS}")
  endif()
  set(CENSUS ${D}/symbols/vu1_micro_census.json)
  if(EXISTS ${P3FES_VU1_DUMPS}/census.json)
    set(CENSUS ${P3FES_VU1_DUMPS}/census.json)
  endif()
  set(OUT ${CMAKE_BINARY_DIR}/vu1_programs)
  set(VU1_COMPILED ${OUT}/vu1_aot_programs.cpp)
  foreach(DUMP ${DUMPS})
    get_filename_component(VA ${DUMP} NAME_WE)
    list(APPEND VU1_COMPILED ${OUT}/vu1_aot_${VA}.cpp)
  endforeach()
  add_custom_command(OUTPUT ${VU1_COMPILED} DEPENDS ${AOTGEN} ${DUMPS} ${CENSUS} VERBATIM
    COMMAND ${AOTGEN} --dumps ${P3FES_VU1_DUMPS} --census ${CENSUS} --out ${OUT} > ${CMAKE_BINARY_DIR}/vu1_aotgen.log)
  set_source_files_properties(${VU1_COMPILED} PROPERTIES COMPILE_OPTIONS "${VU1_OPTIONS}")
endif()
target_sources(p3_gs PRIVATE ${VU1_COMPILED})
find_package(Threads REQUIRED)
target_link_libraries(p3_gs PUBLIC p3_core Threads::Threads)
if(CMAKE_SYSTEM_PROCESSOR STREQUAL "ppc")  # 64-bit atomics; the console build is -mpowerpc64 and has them
  target_link_libraries(p3_gs PUBLIC atomic)
endif()
target_link_libraries(p3_kernel PUBLIC Threads::Threads)

# The movies are decoded without the IPU: the decomp's own decoder (its "native movies"), called by the game's player.
add_library(p3_ipu STATIC ${D}/runtime/ipu/vlc_tables.cpp ${BE}/ipu/mpeg2.cpp ${D}/runtime/ipu/ipu_system.cpp
  ${BE}/ipu/ipu_core.cpp ${BE}/movies/native_movies.cpp ${BE}/movies/mpeg_video.cpp compat/movies.cpp)
target_include_directories(p3_ipu PUBLIC ${BE}/movies)
target_link_libraries(p3_ipu PUBLIC p3_core Threads::Threads)

# The game's functions. Unused ones are not dropped here: this target is also the measure of the code's size.
file(GLOB_RECURSE GAME ${D}/game/src/*.cpp)
foreach(F render/mesh render/core3 render/rw_leaves render/render_game2_hg render/render_im2d render/sweep5a render/render_game2 kwln/task field/finalA unblock/unblock_msg ui/sweep5c facility/shops
        battle/battle_panel battle/battle4 battle/battle5 battle/battle6_panel render/draw_layer model/anim fx/fx_layers fx/fx_epl battle/battle_fx battle/band20_panel battle/band20_bcm battle/field6_shuffle
        ui/font2 ui/ui3 ui/ui5 ui/ui6_comu ui/ui6_party ui/ui6_system boot/boot_panels calendar/calendar battle/battle_camera battle/battle_camera_1 battle/battle_camera_2
        battle/battle_camera_3 battle/battle_camera_4 battle/battle_camera_5)  # adapted
  list(REMOVE_ITEM GAME ${D}/game/src/${F}.cpp)
  get_filename_component(F ${F} NAME)
  list(APPEND GAME ${BE}/game/${F}.cpp)
endforeach()
add_library(p3_game STATIC EXCLUDE_FROM_ALL ${GAME})
target_include_directories(p3_game PRIVATE ${D}/game/include)
target_compile_options(p3_game PRIVATE -O2 -w -ffunction-sections)
target_sources(p3_game PRIVATE ${BE}/game/dispatch.cpp)

# The GS on a GPU: what it would draw as batches for a device, and a device in plain C++.
add_library(p3_gpu STATIC host/gpu/renderer.cpp host/gpu/model.cpp)
target_include_directories(p3_gpu PUBLIC host ${BE}/gs)
target_link_libraries(p3_gpu PUBLIC p3_gs)

# The game itself. `p3boot` runs the user's copy without video; `game_diff` prints what every function of the game does
# to a pseudo-random machine, to compare one host's output with another's.
add_library(p3_machine STATIC EXCLUDE_FROM_ALL host/machine.cpp ${D}/recomp/src/elf_image.cpp)
target_include_directories(p3_machine PUBLIC host ${D}/recomp/src)
target_link_libraries(p3_machine PUBLIC p3_game p3_kernel p3_iop p3_gs p3_ipu p3_game p3_core)
add_executable(p3boot EXCLUDE_FROM_ALL host/boot.cpp)
target_link_libraries(p3boot PRIVATE p3_machine p3_gpu)
add_executable(game_diff EXCLUDE_FROM_ALL host/game_diff.cpp)
target_link_libraries(game_diff PRIVATE p3_game p3_core Threads::Threads)
set(PROGRAMS p3boot game_diff)

# The console's title, p3fes.xex, with xsdk: -DCMAKE_TOOLCHAIN_FILE=<xsdk>/cmake/xsdk.cmake.
if(XSDK)
  add_executable(p3fes EXCLUDE_FROM_ALL host/xenon/xenon_main.cpp host/xenon/screen.cpp host/xenon/sound.cpp host/xenon/xenos.cpp)
  target_include_directories(p3fes PRIVATE host/xenon ${SHARED})
  target_link_libraries(p3fes PRIVATE p3_machine p3_gpu)
  xsdk_add_shaders(p3fes ${SHARED}/x360/xenon/blit.vert ${SHARED}/x360/xenon/blit.frag
    host/xenon/shaders/gs.vert host/xenon/shaders/gs.frag host/xenon/shaders/gs_plain.frag host/xenon/shaders/gs_over.vert host/xenon/shaders/gs_over.frag
    host/xenon/shaders/gs_open.frag host/xenon/shaders/gs_usual.frag host/xenon/shaders/gs_plain_open.frag host/xenon/shaders/gs_mean.frag)
  xsdk_add_xex(p3fes TITLE_ID 0x50334645 NAME "Persona 3 FES")
  list(APPEND PROGRAMS p3fes)
endif()
foreach(t ${PROGRAMS})
  target_link_options(${t} PRIVATE -Wl,--gc-sections)
endforeach()
target_link_libraries(p3_game PUBLIC p3_common)

if(XSDK)  # the console's own code under qemu-system-ppc64, on a stand-in for the console's kernel
  set(CMAKE_CROSSCOMPILING_EMULATOR ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/xenon/run.py
      --xsdk ${XSDK_ROOT} --toolchain ${XSDK_TOOLCHAIN} --timeout 1000
      --file ${D}/tests/ee/vectors/pcsx2_vectors.json --file ${D}/recomp/include/p3fes_recomp_rt.h)
  add_compile_definitions(DOCTEST_CONFIG_NO_POSIX_SIGNALS)
endif()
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
p3_test(vu0_test tests/vu0.cpp)
p3_test(flat_test tests/flat.cpp)
p3_test(wording_test tests/wording.cpp)
p3_test(unpack_test tests/unpack.cpp)

# Kernel and devices, by the decomp's tests of each. Its cases that need the game's files skip themselves without them.
macro(p3_lib_test name libs)
  p3_test(${name} ${ARGN})
  target_link_libraries(${name} PRIVATE ${libs})
endmacro()
set(TK ${BE}/tests/kernel)
p3_lib_test(kernel_tests p3_kernel ${TK}/main.cpp ${TK}/test_bus_time.cpp ${TK}/test_interrupts.cpp ${TK}/test_dmac.cpp
  ${TK}/test_scheduler.cpp ${TK}/test_syscalls.cpp ${TK}/test_native_kernel.cpp)
p3_lib_test(dma_vif1_test "p3_kernel;p3_gs" ${TK}/main.cpp tests/dma_vif1.cpp)
target_include_directories(dma_vif1_test PRIVATE ${TK})
p3_lib_test(disc_tests p3_disc ${T}/hle/main.cpp ${T}/hle/test_disc_sources.cpp ${T}/hle/test_cdvd_hle.cpp)
p3_lib_test(host_file_test p3_disc tests/host_file.cpp)
p3_lib_test(disc_async_test p3_iop tests/disc_async.cpp)
target_include_directories(disc_async_test PRIVATE ${BE}/tests/sif)
p3_lib_test(sound_test p3_iop tests/sound.cpp host/xenon/sound.cpp)
target_include_directories(sound_test PRIVATE host/xenon tests/xsdk_stub)
p3_lib_test(iop_tests p3_iop ${BE}/tests/sif/main.cpp ${BE}/tests/sif/test_protocol.cpp ${BE}/tests/sif/test_sif_core.cpp
  ${BE}/tests/sif/test_servers.cpp ${BE}/tests/sif/test_cdvdfsv.cpp ${BE}/tests/sif/test_adxi.cpp ${BE}/tests/sif/test_dbcman.cpp)
p3_lib_test(audio_tests p3_iop ${BE}/tests/audio/main.cpp ${BE}/tests/audio/test_adx_decoder.cpp ${BE}/tests/audio/test_spu2_voice.cpp)
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/tmp)
target_compile_definitions(audio_tests PRIVATE P3FES_TEST_TMP_DIR="${CMAKE_BINARY_DIR}/tmp")
p3_lib_test(gs_tests p3_gs ${BE}/tests/gs/gs_test_main.cpp ${BE}/tests/gs/test_gs_mem.cpp ${BE}/tests/gs/test_gif.cpp ${BE}/tests/gs/test_gs_draw.cpp
  ${BE}/tests/gs/test_gs_tex.cpp ${BE}/tests/gs/test_gs_fast.cpp ${BE}/tests/gs/test_vif1.cpp ${BE}/tests/gs/test_gs_priv.cpp
  ${BE}/tests/gs/test_gs_output.cpp ${BE}/tests/gs/test_gs_stream.cpp ${BE}/tests/gs/test_gs_pipeline.cpp)
add_test(NAME mods_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/mods.py)
add_test(NAME buttons_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/buttons.py)
p3_lib_test(draws_test p3_gs tests/draws.cpp)
p3_lib_test(gpu_test p3_gpu tests/gpu.cpp)
foreach(PART RANGE 3)  # slow under an emulator: in parts, which ctest -j runs side by side
  add_test(NAME gpu_test_finer_${PART} COMMAND gpu_test 2 ${PART} 4)
endforeach()
if(XSDK)  # the shaders, on xsdk's simulator
  add_test(NAME shaders_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/shaders.py ${XSDK_ROOT} ${XSDK_GLSLANG})
endif()
p3_lib_test(vu1_tests p3_gs ${BE}/tests/vu1/vu1_test_main.cpp ${BE}/tests/vu1/test_vu1_decode.cpp ${BE}/tests/vu1/test_vu1_census.cpp
  ${BE}/tests/vu1/test_vu1_semantics.cpp ${BE}/tests/vu1/test_vu1_batch.cpp)
p3_lib_test(meshes_test p3_gs tests/meshes.cpp ${BE}/tests/meshes/g3_model.cpp)
target_include_directories(meshes_test PRIVATE ${D}/runtime/native)
p3_lib_test(vu1_kernels_test p3_gs tests/vu1_kernels.cpp)
# Invented programs through the generator, against the interpreter bit for bit. (The game's cannot be here.)
set(T1 ${CMAKE_BINARY_DIR}/vu1_test_programs)
set(T1_SOURCES ${T1}/vu1_aot_programs.cpp)
foreach(I RANGE 10 34)
  list(APPEND T1_SOURCES ${T1}/vu1_aot_000000${I}.cpp)
endforeach()
p3_host_tool(${CMAKE_BINARY_DIR}/vu1_programs_tool ${CMAKE_SOURCE_DIR}/tests/vu1_programs.cpp ${V}/vu1_decode.cpp)
add_custom_command(OUTPUT ${T1_SOURCES} DEPENDS ${CMAKE_BINARY_DIR}/vu1_programs_tool ${AOTGEN} VERBATIM
  COMMAND ${CMAKE_BINARY_DIR}/vu1_programs_tool ${T1}/dumps
  COMMAND ${AOTGEN} --dumps ${T1}/dumps --census ${T1}/dumps/census.json --out ${T1} > ${T1}.log)
set_source_files_properties(${T1_SOURCES} PROPERTIES COMPILE_OPTIONS "${VU1_OPTIONS};-O1")
p3_lib_test(vu1_aot_test p3_gs ${BE}/tests/vu1/vu1_test_main.cpp ${BE}/tests/vu1/test_vu1_aot.cpp ${T1_SOURCES})
target_compile_definitions(vu1_aot_test PRIVATE P3FES_VU1_AOT=1 P3FES360_VU1_EXACT=1)
# The same programs as the game's are compiled: a result that is not looked at has to be noticed in another one.
set(LOOKS_SOURCES)
foreach(F ${T1_SOURCES})  # the same files, compiled another way
  get_filename_component(NAME ${F} NAME)
  file(WRITE ${CMAKE_BINARY_DIR}/vu1_looks/${NAME} "#include \"${F}\"\n")
  list(APPEND LOOKS_SOURCES ${CMAKE_BINARY_DIR}/vu1_looks/${NAME})
endforeach()
set_source_files_properties(${LOOKS_SOURCES} PROPERTIES COMPILE_OPTIONS "${VU1_OPTIONS};-O1" OBJECT_DEPENDS "${T1_SOURCES}")
p3_lib_test(vu1_looks_test p3_gs tests/vu1_looks.cpp ${LOOKS_SOURCES})
target_compile_definitions(vu1_looks_test PRIVATE P3FES360_VU1_CHECK=1)
# How long the hand-written one of them takes, if it is among the compiled programs (-DP3FES_VU1_DUMPS=<that folder>).
add_executable(vu1_bench EXCLUDE_FROM_ALL tests/vu1_bench.cpp)
target_link_libraries(vu1_bench PRIVATE p3_gs)
if(XSDK)  # what those files share with the rest of the program must keep the registers they may lose
  add_test(NAME weak_vectors_test COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/xenon/weak_vectors.py
    ${CMAKE_OBJDUMP} ${CMAKE_NM} $<FILTER:$<TARGET_OBJECTS:vu1_aot_test>,INCLUDE,vu1_test_programs> COMMAND_EXPAND_LISTS)
endif()
p3_lib_test(ipu_tests p3_ipu ${BE}/tests/ipu/main.cpp ${BE}/tests/ipu/test_vlc.cpp ${BE}/tests/ipu/test_idct_iq.cpp ${BE}/tests/ipu/test_csc_pack.cpp
  ${BE}/tests/ipu/test_core.cpp ${BE}/tests/ipu/test_system.cpp)
target_link_libraries(ipu_tests PRIVATE p3_kernel)
p3_lib_test(movies_test p3_ipu ${BE}/tests/ipu/main.cpp ${BE}/tests/test_native_movies.cpp tests/movies.cpp)
target_link_libraries(movies_test PRIVATE p3_kernel)
