# Linux build of the runtime exe ("Recompful Joe 2"). No game code is linked: the exe dlopen()s
# data/recompful.so, built on the player's machine by vj/build_module.py.
#   cmake -S vj/linux -B build/linux && cmake --build build/linux
cmake_minimum_required(VERSION 3.20)
project(recompful_joe CXX C)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
get_filename_component(WIIKIT_RUNTIME "${CMAKE_CURRENT_LIST_DIR}/../../wiikit/runtime" ABSOLUTE)
# the exe needs no generated code; runtime.cmake links a `recomp` target, so give it an empty one
file(WRITE ${CMAKE_BINARY_DIR}/recomp_stub.cpp "")
add_library(recomp STATIC ${CMAKE_BINARY_DIR}/recomp_stub.cpp)
include(${WIIKIT_RUNTIME}/runtime.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../vj.cmake)

# the SDL3 launcher (vj/launcher_sdl): the Linux counterpart of the Windows launcher
find_package(SDL3_ttf CONFIG REQUIRED)
file(READ ${CMAKE_CURRENT_LIST_DIR}/../app_linux.cpp _app)
string(REGEX MATCH "#define RECOMPFUL_VERSION \"([^\"]+)\"" _ "${_app}")
add_executable(launcher ${CMAKE_CURRENT_LIST_DIR}/../launcher_sdl/launcher.cpp)
set_target_properties(launcher PROPERTIES OUTPUT_NAME "recompful-joe-2-launcher")
target_compile_definitions(launcher PRIVATE RECOMPFUL_VERSION="${CMAKE_MATCH_1}")
target_link_libraries(launcher PRIVATE SDL3::SDL3 SDL3_ttf::SDL3_ttf)
