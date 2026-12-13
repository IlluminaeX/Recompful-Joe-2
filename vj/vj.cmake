# The port's targets, included by the generated build with
# -DWIIKIT_EXTRA=<this file>: the game's own layer linked into the runtime exe.
# The recompiled game code is NOT linked in: it is built on the player's PC into a DLL
# (the game module, vj/build_module.py) that the exe loads at start. The exe
# exports the runtime services the module calls and writes an import library for it.
# The exe is "Recompful Joe 2.exe": the import library records that name, so the module finds it.
if(WIN32)
  target_sources(wiiboot PRIVATE ${CMAKE_CURRENT_LIST_DIR}/vj.cpp ${CMAKE_CURRENT_LIST_DIR}/app.cpp)
  set_target_properties(wiiboot PROPERTIES OUTPUT_NAME "Recompful Joe 2")
else()
  target_sources(wiiboot PRIVATE ${CMAKE_CURRENT_LIST_DIR}/vj.cpp ${CMAKE_CURRENT_LIST_DIR}/app_linux.cpp)
  set_target_properties(wiiboot PROPERTIES OUTPUT_NAME "recompful-joe-2")
endif()
target_compile_definitions(wiiboot PRIVATE WIIKIT_APP_NAME="Recompful Joe 2" WIIKIT_APP_TITLE="Recompful Joe 2" WIIKIT_APP_MAIN)
foreach(t wiikit_core wiikit_hw wiiboot)
  target_compile_definitions(${t} PRIVATE PPC_BUILD_EXE)
endforeach()
if(WIN32)
  set_property(TARGET wiiboot PROPERTY LINK_LIBRARIES wiikit_core wiikit_hw winmm shell32 user32 gdi32)
else()
  set_property(TARGET wiiboot PROPERTY LINK_LIBRARIES wiikit_core wiikit_hw dl pthread)
endif()
if(TARGET linkcheck)
  set_target_properties(recomp linkcheck PROPERTIES EXCLUDE_FROM_ALL TRUE)
endif()
if(WIN32)
# icon + manifest (UTF-8 paths, DPI aware), compiled once at configure time
find_program(VJ_WINDRES NAMES llvm-windres windres)
if(VJ_WINDRES AND EXISTS ${CMAKE_CURRENT_LIST_DIR}/app.rc)
  execute_process(COMMAND ${VJ_WINDRES} -O coff -i ${CMAKE_CURRENT_LIST_DIR}/app.rc -o ${CMAKE_BINARY_DIR}/app_res.o
                  WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR})
  target_link_options(wiiboot PRIVATE ${CMAKE_BINARY_DIR}/app_res.o)
endif()
# one self-contained GUI exe (no console window) beside SDL3.dll
target_link_options(wiiboot PRIVATE -static -mwindows "-Wl,--out-implib,${CMAKE_BINARY_DIR}/libwiiboot.dll.a")
add_custom_command(TARGET wiiboot POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${CMAKE_BINARY_DIR}/libRecompful Joe 2.dll.a" "${CMAKE_BINARY_DIR}/libwiiboot.dll.a" VERBATIM)
add_custom_command(TARGET wiiboot POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "$<TARGET_FILE:SDL3::SDL3-shared>" "$<TARGET_FILE_DIR:wiiboot>" VERBATIM)
else()
  # the exe exports the runtime services (PPC_API) to the game module it dlopen()s
  target_link_options(wiiboot PRIVATE -rdynamic)
endif()
