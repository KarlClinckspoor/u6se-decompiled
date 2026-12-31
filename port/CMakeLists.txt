# The Savage Empire, native port: GAME.EXE's C from ../SRC (shared with the DOS build), the
# library C it links from ../SRC_S, the port's own C in this folder, and the shared runtime of
# the engine's ports (../runtime, the u6-runtime submodule), on SDL2. Ultima VI's port/CMakeLists.txt
# is the model.
#
#   cmake -S port -B build/port -DCMAKE_BUILD_TYPE=Release
#   cmake --build build/port
cmake_minimum_required(VERSION 3.16)
# macOS 11 (the release's target) unless set: from macOS 12, Apple's linker writes chained fixups,
# which refuse a pointer at an unaligned offset, and DOS's data layout has them (S_questions)
if(NOT CMAKE_OSX_DEPLOYMENT_TARGET AND NOT DEFINED ENV{MACOSX_DEPLOYMENT_TARGET})
	set(CMAKE_OSX_DEPLOYMENT_TARGET 11.0 CACHE STRING "The oldest macOS the port runs on")
endif()
project(seport C)

set(CMAKE_C_STANDARD 99)
set(GAME_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../SRC)
set(LIB_SRC ${CMAKE_CURRENT_SOURCE_DIR}/../SRC_S)
set(EXHUME_INC ${CMAKE_CURRENT_SOURCE_DIR}/../exhume/runtime/include)
if(NOT EXISTS ${EXHUME_INC}/portable.h)
	message(FATAL_ERROR "exhume/runtime/include/portable.h is missing: git submodule update --init")
endif()

find_package(SDL2 CONFIG QUIET)
if(NOT SDL2_FOUND)
	find_package(PkgConfig REQUIRED)
	pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
	set(SDL2_TARGET PkgConfig::SDL2)
else()
	if(TARGET SDL2::SDL2)
		set(SDL2_TARGET SDL2::SDL2)
	else()
		set(SDL2_TARGET ${SDL2_LIBRARIES})
		include_directories(${SDL2_INCLUDE_DIRS})
	endif()
endif()

# the shared runtime (runtime/README.md): Savage Empire gives it rt_game (sys/rtgame.c), the
# fixes' table (sys/fixes.c) and include/gamecompat.h
set(RT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../runtime)
if(NOT EXISTS ${RT_DIR}/runtime.cmake)
	message(FATAL_ERROR "runtime/runtime.cmake is missing: git submodule update --init")
endif()
include(${RT_DIR}/runtime.cmake)
set(RT_HOST_INC ${RT_DIR}/platform ${RT_DIR}/sys ${RT_DIR}/ui ${RT_DIR}/third_party)

set(GAME_C_OPTS -std=gnu89 -fsigned-char -fwrapv -fno-strict-aliasing "SHELL:-include ${RT_INCLUDE}/compat.h" -w)

# ---- GAME.EXE's C, compiled as Turbo C saw it ----
file(GLOB GAME_C ${GAME_SRC}/*.c)
# the library C GAME.EXE links from SAVAGE.EXE's library (SRC/modules.txt's ../SRC_S/ lines)
set(LIB_C ${LIB_SRC}/LIB/HEAP.C ${LIB_SRC}/LIB/HEAPFREE.C ${LIB_SRC}/LIB/MEMORY.C ${LIB_SRC}/LIB/LIBSIZE.C
	${LIB_SRC}/LIB/LIBOPEN.C ${LIB_SRC}/LIB/LIBREAD.C ${LIB_SRC}/LIB/LIBSEEK.C ${LIB_SRC}/LIB/LZC.C
	${LIB_SRC}/music.c)
# (the .C files: C, not the C++ that the upper-case extension means to CMake and gcc)
set_source_files_properties(${LIB_C} PROPERTIES LANGUAGE C COMPILE_OPTIONS "-xc")
# Exhume's record and replay (runtime/replay/replay.c, compiled where it is, as the replay DOS
# build compiles it), with the port's bindings (include/rpport.h, through SRC/rpgame.h) and their
# helpers (game/rpport.c)
set(EXHUME_REPLAY ${CMAKE_CURRENT_SOURCE_DIR}/../exhume/runtime/replay/replay.c)
# gamestat.c's and monsdata.c's variables keep DOS's layout: the port defines each file's as a
# packed block of its own (port/tools/gen_block.py)
list(REMOVE_ITEM GAME_C ${GAME_SRC}/gamestat.c ${GAME_SRC}/monsdata.c)
# the sources with statics in GAME's near data are compiled through a wrapper that lists them
# (game/tu_NAME.c, port/tools/gen_dgroup.py), for the replay dumps' DATA section
file(GLOB TU_WRAP ${CMAKE_CURRENT_SOURCE_DIR}/game/tu_*.c)
foreach(w ${TU_WRAP})
	get_filename_component(n ${w} NAME_WE)
	string(REGEX REPLACE "^tu_" "" n ${n})
	list(REMOVE_ITEM GAME_C ${GAME_SRC}/${n}.c)
	set_property(SOURCE ${w} APPEND PROPERTY COMPILE_DEFINITIONS PORT_TU_${n})
endforeach()
file(GLOB DGROUP_PORT ${CMAKE_CURRENT_SOURCE_DIR}/game/dgroup_port.c)
add_library(segame OBJECT ${GAME_C} ${LIB_C} ${TU_WRAP} ${DGROUP_PORT} game/gamestat_port.c game/monsdata_port.c
	game/rpport.c game/journey.c game/gamekeys.c ${EXHUME_REPLAY})
target_include_directories(segame PRIVATE ${GAME_SRC} ${CMAKE_CURRENT_SOURCE_DIR}/include ${RT_INCLUDE} ${EXHUME_INC}
	${RT_DIR}/sys ${RT_WOU_DIR})
foreach(f ${GAME_C} ${LIB_C})
	get_filename_component(n ${f} NAME_WE)
	set_property(SOURCE ${f} APPEND PROPERTY COMPILE_DEFINITIONS PORT_TU_${n})
endforeach()
if(MSVC AND NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
	message(FATAL_ERROR "build with clang-cl, MinGW or MSYS2: MSVC's cl does not take the game's C89")
endif()
target_compile_options(segame PRIVATE ${GAME_C_OPTS})
if(CMAKE_C_COMPILER_ID MATCHES "Clang")
	target_compile_options(segame PRIVATE -Wno-everything)
endif()

# ---- SAVAGE.EXE's C (SRC_S: its own modules; the library it shares with GAME.EXE is above),
# its names renamed S_* (savage/sport.h, force-included; savage/srename.h and sbss.c from
# port/tools/gen_savage.py), and the port's C of its drivers and assembly (savage/) ----
set(SAVAGE_C ${LIB_SRC}/main.c ${LIB_SRC}/title.c ${LIB_SRC}/sprites.c ${LIB_SRC}/drvdata.c
	${LIB_SRC}/LIB/screen.c ${LIB_SRC}/LIB/surface.c ${LIB_SRC}/LIB/tmdrv.c)
file(GLOB SAVAGE_OSI_C ${LIB_SRC}/OSILIB/*.C)
set_source_files_properties(${SAVAGE_OSI_C} PROPERTIES LANGUAGE C COMPILE_OPTIONS "-xc")
file(GLOB SAVAGE_PORT_C savage/*.c savage/osilib/*.c)
# the sources whose variables SAVAGE.EXE's next run gets back (savage/skeep.c) are compiled
# through savage/keep/stu_*.c instead (port/tools/gen_savage.py): out of the lists by name
include(${CMAKE_CURRENT_SOURCE_DIR}/savage/keep/keep.cmake)
foreach(orig ${SAVAGE_KEEP_GAME_ORIG} ${SAVAGE_KEEP_PORT_ORIG})
	get_filename_component(n ${orig} NAME)
	string(REPLACE "." "\\." n ${n})
	list(FILTER SAVAGE_C EXCLUDE REGEX "/${n}$")
	list(FILTER SAVAGE_OSI_C EXCLUDE REGEX "/${n}$")
	list(FILTER SAVAGE_PORT_C EXCLUDE REGEX "/${n}$")
endforeach()
list(APPEND SAVAGE_C ${SAVAGE_KEEP_GAME})
list(APPEND SAVAGE_PORT_C ${SAVAGE_KEEP_PORT})
set(SAVAGE_INC ${CMAKE_CURRENT_SOURCE_DIR}/savage ${CMAKE_CURRENT_SOURCE_DIR}/savage/osilib ${LIB_SRC}
	${CMAKE_CURRENT_SOURCE_DIR}/include ${RT_INCLUDE} ${EXHUME_INC} ${RT_DIR}/sys ${CMAKE_CURRENT_SOURCE_DIR}/sys
	${RT_WOU_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/gfx
	${CMAKE_CURRENT_SOURCE_DIR} ${RT_HOST_INC})
add_library(ssavage OBJECT ${SAVAGE_C} ${SAVAGE_OSI_C})
target_include_directories(ssavage PRIVATE ${SAVAGE_INC})
target_compile_options(ssavage PRIVATE -std=gnu89 -fsigned-char -fwrapv -fno-strict-aliasing
	"SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/savage/sport.h" -w)
add_library(ssavport OBJECT ${SAVAGE_PORT_C})
target_include_directories(ssavport PRIVATE ${SAVAGE_INC})
target_compile_options(ssavport PRIVATE -fsigned-char -fwrapv -fno-strict-aliasing
	"SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/savage/sport.h")
if(CMAKE_C_COMPILER_ID MATCHES "Clang")
	target_compile_options(ssavage PRIVATE -Wno-everything)
endif()
if(NOT WIN32)
	target_compile_definitions(ssavport PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
endif()

# ---- the port: its own C, and the runtime's Worlds of Ultima layer (runtime/wou: the OSI, timer,
# input, DOS calls, STRAX.DRV, the library's EMS, PIT, file and LZW routines), which Martian Dreams
# links too ----
file(GLOB PORT_C sys/*.c gfx/*.c)
list(APPEND PORT_C ${RT_WOU_C})
# the version that F11 shows (Display tab): the first line of RELEASE_NOTES.md, the one place that has it
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/RELEASE_NOTES.md RELEASE_LINE LIMIT_COUNT 1 ENCODING UTF-8)
if(NOT RELEASE_LINE MATCHES "^Version ([0-9][0-9.]*( (alpha|beta|rc) [0-9]+)?) of ")
	message(FATAL_ERROR "RELEASE_NOTES.md does not start with \"Version N of\"")
endif()
set_property(SOURCE sys/rtgame.c APPEND PROPERTY COMPILE_DEFINITIONS "PORT_VERSION=\"${CMAKE_MATCH_1}\"")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/RELEASE_NOTES.md)
add_executable(se ${PORT_C} $<TARGET_OBJECTS:rt> $<TARGET_OBJECTS:segame> $<TARGET_OBJECTS:ssavage>
	$<TARGET_OBJECTS:ssavport>)
target_include_directories(se PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/sys ${RT_WOU_DIR}
	${CMAKE_CURRENT_SOURCE_DIR}/gfx ${RT_HOST_INC})
target_compile_options(se PRIVATE -fsigned-char -fwrapv -fno-strict-aliasing "SHELL:-iquote ${RT_INCLUDE}")
target_link_libraries(se PRIVATE ${SDL2_TARGET} m)
if(WIN32)
	target_link_options(se PRIVATE -mwindows)
	target_link_libraries(se PRIVATE ole32 shell32)
endif()
if(NOT WIN32)
	target_compile_definitions(se PRIVATE _POSIX_C_SOURCE=200809L _DEFAULT_SOURCE)
endif()
