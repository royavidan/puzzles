# Android NDK platform configuration.
# Builds all puzzles into a single COMBINED JNI shared library (`libpuzzles.so`)
# consumed by the Kotlin/Android app in `android/`.

set(build_individual_puzzles FALSE)
set(build_cli_programs FALSE)
set(build_gui_programs FALSE)

set(platform_common_sources ${PUZZLES_CORE_DIR}/printing.cpp)
set(platform_gui_libs)
set(platform_libs log android)

function(get_platform_puzzle_extra_source_files OUTVAR NAME AUXILIARY)
  set(${OUTVAR} PARENT_SCOPE)
endfunction()

function(set_platform_gui_target_properties TARGET)
endfunction()

function(set_platform_puzzle_target_properties NAME TARGET)
endfunction()

function(build_platform_extras)
  write_generated_games_header()

  add_library(puzzles SHARED
    ${PUZZLES_PLATFORM_DIR}/android/android.cpp
    ${PUZZLES_CORE_DIR}/list.cpp
    ${puzzle_sources})

  target_compile_definitions(puzzles PRIVATE COMBINED)
  target_include_directories(puzzles PRIVATE
    ${generated_include_dir}
    ${PUZZLES_PLATFORM_DIR}/android)
  target_link_libraries(puzzles PRIVATE common ${platform_libs})
endfunction()
