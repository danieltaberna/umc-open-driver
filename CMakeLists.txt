cmake_minimum_required(VERSION 3.28)
project(umc22 VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static CRT: the ASIO DLL is loaded into arbitrary hosts, so we avoid a VC++ redist dependency.
# All executables/DLLs land in build/bin/<config> so the installer finds them in one place.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(MSVC)
  # C4324: padding from alignas is intentional (cache-line separation of shared atomics).
  add_compile_options(/W4 /permissive- /utf-8 /Zc:__cplusplus /wd4324)
  add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE _WIN32_WINNT=0x0A00)
endif()

add_subdirectory(src/usb)
add_subdirectory(src/dsp)
add_subdirectory(src/service)
add_subdirectory(src/asio)
add_subdirectory(tools/umc22_probe)
add_subdirectory(tools/umc22_setup)

enable_testing()
add_subdirectory(tests)
