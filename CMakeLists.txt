cmake_minimum_required(VERSION 3.5)

project(puzzles
  LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(PUZZLES_ROOT_DIR "${CMAKE_CURRENT_LIST_DIR}")
set(PUZZLES_INCLUDE_DIR "${CMAKE_CURRENT_LIST_DIR}/include")
set(PUZZLES_SRC_DIR "${CMAKE_CURRENT_LIST_DIR}/src")
set(PUZZLES_CORE_DIR "${PUZZLES_SRC_DIR}/core")
set(PUZZLES_PLATFORM_DIR "${PUZZLES_SRC_DIR}/platform")
include(cmake/setup.cmake)

add_library(core_obj OBJECT
  ${PUZZLES_CORE_DIR}/combi.cpp
  ${PUZZLES_CORE_DIR}/divvy.c
  ${PUZZLES_CORE_DIR}/draw-poly.c
  ${PUZZLES_CORE_DIR}/drawing.cpp
  ${PUZZLES_CORE_DIR}/dsf.cpp
  ${PUZZLES_CORE_DIR}/findloop.cpp
  ${PUZZLES_CORE_DIR}/grid.cpp
  ${PUZZLES_CORE_DIR}/latin.cpp
  ${PUZZLES_CORE_DIR}/laydomino.c
  ${PUZZLES_CORE_DIR}/loopgen.c
  ${PUZZLES_CORE_DIR}/malloc.c
  ${PUZZLES_CORE_DIR}/matching.c
  ${PUZZLES_CORE_DIR}/midend.cpp
  ${PUZZLES_CORE_DIR}/misc.cpp
  ${PUZZLES_CORE_DIR}/penrose.c
  ${PUZZLES_CORE_DIR}/penrose-legacy.c
  ${PUZZLES_CORE_DIR}/ps.cpp
  ${PUZZLES_CORE_DIR}/random.c
  ${PUZZLES_CORE_DIR}/sort.c
  ${PUZZLES_CORE_DIR}/tdq.cpp
  ${PUZZLES_CORE_DIR}/tree234.c
  ${PUZZLES_CORE_DIR}/version.c
  ${platform_common_sources})
add_library(core STATIC $<TARGET_OBJECTS:core_obj>)
add_library(common STATIC $<TARGET_OBJECTS:core_obj>
  ${PUZZLES_CORE_DIR}/hat.c
  ${PUZZLES_CORE_DIR}/spectre.c)

cliprogram(polygon-test ${PUZZLES_CORE_DIR}/draw-poly.c
  SDL2_LIB COMPILE_DEFINITIONS STANDALONE_POLYGON)

include_directories(${PUZZLES_INCLUDE_DIR} ${PUZZLES_CORE_DIR})

set(abcd_crop 420x420 192x192+108+108)
set(ascent_crop 420x420 210x210+75+15)
set(boats_crop 420x420 128x128+188+22)
set(crossing_crop 504x504 180x180+167+139)
set(rome_crop 420x420 180x180+90+30)
set(salad_crop 420x420 180x180+120+0)
set(seismic_crop 420x420 180x180+90+30)
set(spokes_crop 360x360 180x180+120+180)
set(subsets_crop 288x360 80x80+90+150)

add_subdirectory(src/games)
add_subdirectory(src/unfinished)
add_subdirectory(src/auxiliary)

if(build_cli_programs)
  write_generated_games_header()
  include(CheckFunctionExists)
  check_function_exists(HF_ITER HAVE_HF_ITER)
  set(WITH_LIBFUZZER OFF
    CACHE BOOL "Build fuzzpuzz using Clang's libFuzzer")
  cliprogram(fuzzpuzz ${PUZZLES_CORE_DIR}/fuzzpuzz.cpp ${PUZZLES_CORE_DIR}/list.cpp ${puzzle_sources}
    COMPILE_DEFINITIONS COMBINED $<$<BOOL:${WITH_LIBFUZZER}>:OMIT_MAIN>
    $<$<BOOL:${HAVE_HF_ITER}>:HAVE_HF_ITER>)
  target_include_directories(fuzzpuzz PRIVATE ${generated_include_dir})
  if(WITH_LIBFUZZER)
    target_compile_options(fuzzpuzz PRIVATE -fsanitize=fuzzer)
    set_target_properties(fuzzpuzz PROPERTIES LINK_FLAGS -fsanitize=fuzzer)
  endif()
endif()

build_extras()
