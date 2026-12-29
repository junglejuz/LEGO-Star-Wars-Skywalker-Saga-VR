cmake_minimum_required(VERSION 3.21)
# LEGO Star Wars The Skywalker Saga VR mod (legoswvr), made by tools/new_mod.py on 2026-12-25 from vrcore 0.1.0.
# Build: cmake -S . -B build64 -A x64  &&  cmake --build build64 --config RelWithDebInfo
project(LEGOSWVR VERSION 0.0.1 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")   # NVIDIA's DLSS library is built for it
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../vrcore/CMakeLists.txt")      # our workspace; everyone else gets the copy in this repository
  get_filename_component(VRCORE_DEFAULT "${CMAKE_CURRENT_SOURCE_DIR}/../vrcore" ABSOLUTE)
else()
  set(VRCORE_DEFAULT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/vrcore")
endif()
set(VRCORE_DIR "${VRCORE_DEFAULT}" CACHE PATH "the shared core this mod is built on")
set(VRCORE_SMOKE OFF CACHE BOOL "" FORCE)
add_subdirectory("${VRCORE_DIR}" vrcore)
function(all_targets_dll_runtime dir)   # the core is /MT by itself; every part linked into this mod must match NVIDIA's library
  get_property(ts DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
  foreach(t IN LISTS ts)
    set_property(TARGET ${t} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  endforeach()
  get_property(ds DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
  foreach(d IN LISTS ds)
    all_targets_dll_runtime("${d}")
  endforeach()
endfunction()
all_targets_dll_runtime("${VRCORE_DIR}")

add_library(legoswvr SHARED src/game.cpp src/adapter.cpp src/paths.cpp src/probe.cpp src/stereo.cpp src/settings.cpp src/panel.cpp src/history.cpp src/lights.cpp src/floor.cpp src/headaim.cpp src/reticle.cpp src/sharptex.cpp src/dlss.cpp src/osr.cpp src/markers.cpp src/test_run.cpp src/recorder.cpp src/vr_pad.cpp $<TARGET_OBJECTS:vrcore_entry>)
target_include_directories(legoswvr PRIVATE third_party/ngx/include)
target_link_libraries(legoswvr PRIVATE vrcore d3dcompiler "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ngx/lib/nvsdk_ngx_d.lib")
target_compile_options(legoswvr PRIVATE /utf-8)
target_compile_definitions(legoswvr PRIVATE MOD_NAME="legoswvr")

# The stand-in DLL the game loads (it loads legoswvr.dll only for VR launches: launch.ini VR=1 or the launcher's token).
vrcore_add_proxy(legoswvr_proxy dinput8 MOD_DLL legoswvr.dll LAUNCH_INI "legoswvr/launch.ini" INI_SECTION LEGOSWVR TOKEN_ENV LEGOSWVR_VR)

# offline check of the DLSS step (no game, no headset): tests/dlss_offline.cpp
add_executable(dlss_offline EXCLUDE_FROM_ALL tests/dlss_offline.cpp src/dlss.cpp)
target_include_directories(dlss_offline PRIVATE third_party/ngx/include src)
target_link_libraries(dlss_offline PRIVATE vrcore d3d11 dxgi d3dcompiler "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ngx/lib/nvsdk_ngx_d.lib")
# offline check of the OSR step against a known true picture: tests/osr_offline.cpp
add_executable(osr_offline EXCLUDE_FROM_ALL tests/osr_offline.cpp src/osr.cpp)
target_include_directories(osr_offline PRIVATE src)
target_link_libraries(osr_offline PRIVATE vrcore d3d11 dxgi d3dcompiler)

# replay of pictures recorded in the game (`record N`): one eye goes in, the made eye is compared with the really drawn one. tests/replay_offline.cpp
add_executable(replay_offline EXCLUDE_FROM_ALL tests/replay_offline.cpp src/osr.cpp)
target_include_directories(replay_offline PRIVATE src)
target_link_libraries(replay_offline PRIVATE vrcore d3d11 dxgi d3dcompiler)

# the panel's sliders with made-up button presses (no graphics card): tests/slider_test.cpp
add_executable(slider_test EXCLUDE_FROM_ALL tests/slider_test.cpp)
target_link_libraries(slider_test PRIVATE vrcore)

add_executable(markers_test tests/markers_test.cpp src/markers.cpp)
target_link_libraries(markers_test PRIVATE vrcore d3d11 dxgi d3dcompiler)
# the rectangles lights and reflections are drawn in, against thousands of points (no game, no graphics card): tests/rect_test.cpp
add_executable(rect_test EXCLUDE_FROM_ALL tests/rect_test.cpp)

# the lowest height of the eyes (no game): tests/floor_test.cpp
add_executable(floor_test EXCLUDE_FROM_ALL tests/floor_test.cpp)

# head aiming against a made-up game (no game, no graphics card): tests/headaim_test.cpp
add_executable(headaim_test EXCLUDE_FROM_ALL tests/headaim_test.cpp)
# the aiming reticle on its own layer, on a software graphics device (no game): tests/reticle_test.cpp
add_executable(reticle_test EXCLUDE_FROM_ALL tests/reticle_test.cpp src/reticle.cpp src/markers.cpp)
target_link_libraries(reticle_test PRIVATE vrcore d3d11 dxgi d3dcompiler)
