# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.25)
project(eurofighter-typhoon LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
add_compile_options(-Wall -Wextra -Wshadow)

include(CTest)
include(GNUInstallDirs)
find_package(OpenMP REQUIRED)
find_package(OpenGL REQUIRED)
find_package(SDL3 REQUIRED)
find_package(OpenXR CONFIG)

add_library(typhoon STATIC
  src/archive.cpp src/flight.cpp src/image.cpp src/model.cpp src/monster.cpp src/names.cpp src/obj.cpp src/shape.cpp src/traffic.cpp
  src/weapons.cpp src/world.cpp)
target_include_directories(typhoon PUBLIC src)
target_link_libraries(typhoon PRIVATE OpenMP::OpenMP_CXX)
target_compile_definitions(typhoon PUBLIC
  TYPHOON_NAMES="${CMAKE_INSTALL_FULL_DATADIR}/eurofighter-typhoon/typhoon.paths"
  TYPHOON_MODELS="${CMAKE_INSTALL_FULL_DATADIR}/eurofighter-typhoon/models")

add_executable(typhoondat src/typhoondat.cpp)
target_link_libraries(typhoondat PRIVATE typhoon)

add_library(render STATIC src/cockpit.cpp src/effects.cpp src/lines.cpp src/render.cpp src/scene.cpp)
target_link_libraries(render PUBLIC typhoon SDL3::SDL3 OpenGL::GL)

add_executable(typhoonview src/typhoonview.cpp)
target_link_libraries(typhoonview PRIVATE render)

add_executable(typhoonworld src/typhoonworld.cpp)
target_link_libraries(typhoonworld PRIVATE render)

# Without OpenXR only the simulated headset is available
add_executable(typhoonfly src/headset.cpp src/typhoonfly.cpp)
target_link_libraries(typhoonfly PRIVATE render)
# Structures of OpenXR are normally only initialized with their type
set_source_files_properties(src/headset.cpp PROPERTIES COMPILE_OPTIONS -Wno-missing-field-initializers)
if(OpenXR_FOUND)
  target_compile_definitions(typhoonfly PRIVATE TYPHOON_OPENXR)
  target_link_libraries(typhoonfly PRIVATE OpenXR::openxr_loader ${CMAKE_DL_LIBS})
endif()

if(BUILD_TESTING)
  add_executable(test_formats tests/test_formats.cpp)
  target_link_libraries(test_formats PRIVATE typhoon)
  add_test(NAME formats COMMAND test_formats)
  add_executable(test_flight tests/test_flight.cpp)
  target_link_libraries(test_flight PRIVATE typhoon)
  add_test(NAME flight COMMAND test_flight)
  add_executable(test_traffic tests/test_traffic.cpp)
  target_link_libraries(test_traffic PRIVATE typhoon)
  add_test(NAME traffic COMMAND test_traffic)
  add_executable(test_combat tests/test_combat.cpp)
  target_link_libraries(test_combat PRIVATE typhoon)
  add_test(NAME combat COMMAND test_combat)
  add_executable(test_vr tests/test_vr.cpp)
  target_link_libraries(test_vr PRIVATE typhoon)
  add_test(NAME vr COMMAND test_vr)
endif()

install(TARGETS typhoondat typhoonview typhoonworld typhoonfly)
install(DIRECTORY data/models DESTINATION ${CMAKE_INSTALL_DATADIR}/eurofighter-typhoon)
install(FILES data/typhoon.paths DESTINATION ${CMAKE_INSTALL_DATADIR}/eurofighter-typhoon)
