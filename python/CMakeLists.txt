cmake_minimum_required(VERSION 3.26)
if(XCLANG_VERSION)
    include(FetchContent)
    FetchContent_Declare(xclang GIT_REPOSITORY https://github.com/clice-io/xclang
                         GIT_TAG "${XCLANG_VERSION}" GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(xclang)
    include("${xclang_SOURCE_DIR}/packages/cmake/xclang.cmake")
endif()
project(fastbdf_python LANGUAGES CXX)
find_package(Python 3.10 REQUIRED COMPONENTS Interpreter Development.Module OPTIONAL_COMPONENTS Development.SABIModule)
if(SKBUILD_SABI_COMPONENT STREQUAL "Development.SABIModule" AND NOT TARGET Python::SABIModule)
    message(FATAL_ERROR "An abi3 wheel requires Python Stable ABI development files")
endif()
find_package(nanobind CONFIG REQUIRED)
add_subdirectory(.. fastbdf-core EXCLUDE_FROM_ALL)
# Keep the build's optimization level for the sample decoding loops compiled
# into the extension. Nanobind's size optimization slowed BDF reads with GCC.
nanobind_add_module(fastbdf_python STABLE_ABI NOMINSIZE bindings.cpp writer.cpp)
target_include_directories(fastbdf_python PRIVATE include)
# nanobind 3.1 uses stderr in its public headers. Limited-API Python.h
# and libc++ do not transitively include stdio.h.
if(UNIX AND TARGET nanobind-static-abi3 AND nanobind_VERSION VERSION_EQUAL "3.1.0")
    target_compile_options(nanobind-static-abi3 PUBLIC "SHELL:-include Python.h -include stdio.h")
endif()
target_link_libraries(fastbdf_python PRIVATE fastbdf::fastbdf)
set_target_properties(fastbdf_python PROPERTIES OUTPUT_NAME fastbdf)
install(TARGETS fastbdf_python LIBRARY DESTINATION . RUNTIME DESTINATION .)
nanobind_add_stub(fastbdf_stubs
    MODULE fastbdf
    OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/fastbdf.pyi"
    PYTHON_PATH "$<TARGET_FILE_DIR:fastbdf_python>"
    PATTERN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/stubgen.patterns"
    INCLUDE_PRIVATE
    DEPENDS fastbdf_python)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/fastbdf.pyi" DESTINATION fastbdf-stubs RENAME __init__.pyi)
