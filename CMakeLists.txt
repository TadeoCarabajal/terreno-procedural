# CMake compila el núcleo (sin Godot), las pruebas y la herramienta de consola.
# La GDExtension se compila con SCons (ver SConstruct), que es el sistema
# oficial de godot-cpp.
cmake_minimum_required(VERSION 3.20)
project(terreno_procedural LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_library(tp_core STATIC
  core/src/cube_sphere.cpp
  core/src/noise.cpp
  core/src/drainage.cpp
  core/src/maps.cpp
  core/src/climate.cpp
  core/src/terrain_field.cpp
  core/src/chunk_mesher.cpp
  core/src/terrain_streamer.cpp
  core/src/thread_pool.cpp
)
find_package(Threads REQUIRED)
target_link_libraries(tp_core PUBLIC Threads::Threads)
target_include_directories(tp_core PUBLIC core/include)
if(MSVC)
  target_compile_options(tp_core PRIVATE /W4 /utf-8)
else()
  target_compile_options(tp_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(drainage_preview tools/drainage_preview.cpp tools/png_writer.cpp)
target_link_libraries(drainage_preview PRIVATE tp_core)

enable_testing()
add_executable(core_tests tests/core_tests.cpp)
target_link_libraries(core_tests PRIVATE tp_core)
add_test(NAME core_tests COMMAND core_tests)
