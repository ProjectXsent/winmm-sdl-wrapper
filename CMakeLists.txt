cmake_minimum_required(VERSION 3.16)
project(winmm_sdl3 CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
  # Static CRT (/MT): no vcruntime/UCRT redistributable needed (Windows 7 friendly).
  # Note: with -DSTATIC_SDL=ON the SDL3 static library must be built with /MT too.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
endif()

# Point CMAKE_PREFIX_PATH (or SDL3_DIR) at the SDL3 "devel" package that
# matches the architecture you are building (x86 for 32-bit games, x64 otherwise).
find_package(SDL3 REQUIRED CONFIG)

option(STATIC_SDL "Link SDL3 statically (no SDL3.dll needed)" OFF)

add_library(winmm SHARED src/winmm_sdl3.cpp src/sdlpad.cpp src/winmm.def)
set_target_properties(winmm PROPERTIES PREFIX "" OUTPUT_NAME "winmm")

if(STATIC_SDL)
  target_link_libraries(winmm PRIVATE SDL3::SDL3-static)
else()
  target_link_libraries(winmm PRIVATE SDL3::SDL3)
endif()

if(MINGW)
  # undecorated stdcall export names; static runtime so no extra DLLs are needed
  target_link_options(winmm PRIVATE -static -static-libgcc -static-libstdc++ -Wl,--kill-at)
endif()

# Copy the ini next to the built dll
add_custom_command(TARGET winmm POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          ${CMAKE_CURRENT_SOURCE_DIR}/winmm_sdl.ini $<TARGET_FILE_DIR:winmm>/winmm_sdl.ini)