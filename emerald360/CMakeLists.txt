# emerald360: cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DMGBA=<mgba 0.10.5>
#             -DCMAKE_TOOLCHAIN_FILE=<xsdk>/cmake/xsdk.cmake -DXSDK_TOOLCHAIN=<toolchain>
cmake_minimum_required(VERSION 3.25)
project(emerald360 C)

set(MGBA "" CACHE PATH "mGBA 0.10.5's source")
if(NOT EXISTS "${MGBA}/src/gba/gba.c")
	message(FATAL_ERROR "-DMGBA=<folder with mGBA 0.10.5's source>")
endif()

# mGBA's GBA core alone: no debugger, threads, GL or file formats of its own.
set(GEN "${CMAKE_CURRENT_BINARY_DIR}/mgba")
file(WRITE "${GEN}/version.c" "#include <mgba/core/version.h>\n\
const char* const gitCommit = \"\"; const char* const gitCommitShort = \"\"; const char* const gitBranch = \"0.10.5\";\n\
const int gitRevision = 0; const char* const binaryName = \"mgba\"; const char* const projectName = \"mGBA\";\n\
const char* const projectVersion = \"0.10.5\";\n")
file(GLOB MGBA_SOURCES
	"${MGBA}/src/arm/*.c" "${MGBA}/src/gba/*.c" "${MGBA}/src/gba/cart/*.c" "${MGBA}/src/gba/cheats/*.c"
	"${MGBA}/src/gba/extra/audio-mixer.c" "${MGBA}/src/gb/audio.c"
	"${MGBA}/src/gba/renderers/cache-set.c" "${MGBA}/src/gba/renderers/common.c"
	"${MGBA}/src/gba/renderers/software-*.c" "${MGBA}/src/gba/renderers/video-software.c"
	"${MGBA}/src/gba/sio/gbp.c" "${MGBA}/src/gba/sio/joybus.c" "${MGBA}/src/gba/sio/lockstep.c")
foreach(f bitmap-cache cache-set cheats config core directories input interface lockstep log map-cache serialize sync
		tile-cache timing)
	list(APPEND MGBA_SOURCES "${MGBA}/src/core/${f}.c")
endforeach()
foreach(f circle-buffer configuration crc32 formatting gbk-table hash memory patch patch-fast patch-ips patch-ups
		ring-fifo string table vfs vfs/vfs-mem vfs/vfs-file)
	list(APPEND MGBA_SOURCES "${MGBA}/src/util/${f}.c")
endforeach()
list(APPEND MGBA_SOURCES "${MGBA}/src/third-party/blip_buf/blip_buf.c" "${MGBA}/src/third-party/inih/ini.c"
	"${GEN}/version.c")
add_library(mgba STATIC ${MGBA_SOURCES})
set_target_properties(mgba PROPERTIES C_STANDARD 11 C_EXTENSIONS ON)
target_include_directories(mgba PUBLIC "${MGBA}/include" "${MGBA}/src")
target_compile_definitions(mgba PUBLIC M_CORE_GBA MINIMAL_CORE=2 DISABLE_THREADING USE_VFS_FILE
	PRIVATE _GNU_SOURCE HAVE_STRDUP HAVE_STRNDUP HAVE_STRLCPY HAVE_LOCALTIME_R HAVE_LOCALE HAVE_STRTOF_L
		INI_HANDLER_LINENO=0)
target_compile_options(mgba PRIVATE -O3 -w -fno-strict-aliasing)

# The shaders, each .frag with common.glsl in it.
set(SHADERS "${CMAKE_CURRENT_BINARY_DIR}/shaders")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/common.glsl")
file(READ shaders/common.glsl COMMON)
file(GLOB SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.vert"
	"${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.frag")
set(EXPANDED)
foreach(f ${SOURCES})
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${f}")
	get_filename_component(name "${f}" NAME)
	file(READ "${f}" text)
	string(REPLACE "#include \"common.glsl\"\n" "${COMMON}" text "${text}")
	file(CONFIGURE OUTPUT "${SHADERS}/${name}" CONTENT "${text}" @ONLY)
	list(APPEND EXPANDED "${SHADERS}/${name}")
endforeach()

add_executable(emerald360 src/main.c src/emu.c src/emerald.c src/assets.c src/render.c src/viewer.c)
set_target_properties(emerald360 PROPERTIES C_STANDARD 17 C_EXTENSIONS ON)
target_compile_options(emerald360 PRIVATE -O2 -Wall -Wextra -fno-strict-aliasing)
target_link_libraries(emerald360 PRIVATE mgba m)
xsdk_add_shaders(emerald360 ${EXPANDED})
xsdk_add_xex(emerald360 TITLE_ID 0x45333630 NAME "Pokemon Emerald 3D" VERSION 0.1.0.0)
