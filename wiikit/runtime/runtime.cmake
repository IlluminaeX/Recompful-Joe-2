# The wiikit runtime, included by the generated CMakeLists.txt.
#   wiikit_core  guest memory, dispatch, hooks, the address space above 0xC0000000
#   wiikit_stub  no hardware: tests that only call the game's own code
#   wiikit_hw    the Wii replaced: OS threads and interrupts, the hardware
#                registers, IOS, the renderer (SDL3, OpenGL 4.5), the audio
#                mixer and output (SDL3); with
#                wiiboot, the game boots
# A target links wiikit_core, one of stub/hw, then recomp.
set(_rt ${CMAKE_CURRENT_LIST_DIR})
add_library(wiikit_core OBJECT ${_rt}/core.cpp ${_rt}/mem.cpp ${_rt}/rso.cpp)
add_library(wiikit_stub OBJECT ${_rt}/services_stub.cpp)
add_library(wiikit_hw OBJECT ${_rt}/os.cpp ${_rt}/hw.cpp ${_rt}/memcard.cpp ${_rt}/gx.cpp ${_rt}/ios.cpp ${_rt}/sysconf.cpp
            ${_rt}/disc.cpp ${_rt}/boot.cpp ${_rt}/wpad.cpp ${_rt}/ax.cpp ${_rt}/audio.cpp
            ${_rt}/video.cpp ${_rt}/gxshader.cpp ${_rt}/gxtex.cpp ${_rt}/glyphs.cpp ${_rt}/achieve.cpp ${_rt}/overlay_text.cpp ${_rt}/savestate.cpp)
# Recomp Achievements (RecompLauncher), vendored: wiikit/third_party/rl-achievements (C, so C is enabled here).
# Its memory rules are read by rcheevos' runtime.
enable_language(C)
set(_ra ${_rt}/../third_party/rl-achievements/sdk)
set(_rc ${_ra}/third_party/rcheevos/src)
file(GLOB _rc_src ${_rc}/runtime/*.c ${_rc}/util/*.c)
add_library(rl_achievements STATIC ${_ra}/src/rl_achievements.c ${_ra}/third_party/cjson/cJSON.c ${_rc_src})
target_include_directories(rl_achievements PUBLIC ${_ra}/include ${_ra}/third_party/rcheevos/include
                           PRIVATE ${_ra}/third_party/rcheevos/src ${_ra}/third_party/cjson)
target_compile_definitions(rl_achievements PRIVATE RC_DISABLE_LUA)
target_compile_options(rl_achievements PRIVATE -w)
target_link_libraries(rl_achievements PUBLIC pthread)
find_package(SDL3 REQUIRED CONFIG)
target_link_libraries(wiikit_hw PUBLIC rl_achievements)
target_link_libraries(wiikit_hw PUBLIC SDL3::SDL3)
foreach(t wiikit_core wiikit_stub wiikit_hw)
  target_include_directories(${t} PUBLIC ${_rt})
endforeach()
add_executable(wiiboot ${_rt}/wiiboot.cpp)
target_link_libraries(wiiboot wiikit_core wiikit_hw recomp)
if(WIN32)
  target_link_libraries(wiiboot winmm gdi32)
endif()
