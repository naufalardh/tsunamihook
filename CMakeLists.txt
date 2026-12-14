cmake_minimum_required(VERSION 3.21)
project(TsunamiMod CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "ViceHook plugins are x64 only")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(VICEHOOK_SDK "${CMAKE_SOURCE_DIR}/SDK" CACHE PATH "ViceHook SDK folder (inc/ and lib/)")

add_library(TsunamiMod SHARED
  src/hooks.cpp
  src/water_engine.cpp
  src/plugin.cpp
)
set_target_properties(TsunamiMod PROPERTIES SUFFIX ".asi")
target_include_directories(TsunamiMod PRIVATE "${VICEHOOK_SDK}/inc" "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(TsunamiMod PRIVATE "${VICEHOOK_SDK}/lib/ViceHook.lib")
target_compile_definitions(TsunamiMod PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
if(MSVC)
  target_compile_options(TsunamiMod PRIVATE /W4 /utf-8)
else()
  target_compile_options(TsunamiMod PRIVATE -Wall -Wextra -Wno-class-memaccess -Wno-cast-function-type)
endif()
