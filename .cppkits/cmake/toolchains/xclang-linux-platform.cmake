file(TO_CMAKE_PATH "$ENV{LINUX_SYSROOT}" CMAKE_SYSROOT)
if(NOT IS_ABSOLUTE "${CMAKE_SYSROOT}" OR NOT IS_DIRECTORY "${CMAKE_SYSROOT}")
    message(FATAL_ERROR "Set LINUX_SYSROOT to the absolute path of the target Linux development sysroot.")
endif()
set(XCLANG_STDLIB platform)
# CMake probes the standard library before xclang's target compile options apply.
set(CMAKE_CXX_COMPILER_ARG1 "-stdlib=platform")
include("${CMAKE_CURRENT_LIST_DIR}/xclang-linux.cmake")
