cmake_minimum_required(VERSION 3.25)
option(FASTBDF_TESTS "Build native GoogleTest tests" OFF)
option(FASTBDF_INTEROP "Build EDFlib differential tests" OFF)
option(FASTBDF_BIOSIG "Build BioSig differential tests" OFF)
option(FASTBDF_BENCHMARKS "Build native Google Benchmark workloads" OFF)
option(FASTBDF_MNE "Build Python/MNE comparison tools" OFF)
option(FASTBDF_USE_SIMD "Use SIMD sample codec instructions available on the compilation target" ON)
option(FASTBDF_BUILD_MODULES "Build the C++20 fastbdf module" OFF)

# The vcpkg toolchain reads manifest features during project().
if(FASTBDF_TESTS OR FASTBDF_INTEROP OR FASTBDF_BIOSIG)
    list(APPEND VCPKG_MANIFEST_FEATURES tests)
endif()
if(FASTBDF_INTEROP OR FASTBDF_BENCHMARKS)
    list(APPEND VCPKG_MANIFEST_FEATURES interop)
endif()
if(FASTBDF_BENCHMARKS)
    list(APPEND VCPKG_MANIFEST_FEATURES benchmarks)
endif()

project(fastbdf VERSION 0.0.1 LANGUAGES CXX)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

add_library(fastbdf INTERFACE)
add_library(fastbdf::fastbdf ALIAS fastbdf)
target_compile_features(fastbdf INTERFACE cxx_std_20)
if(NOT FASTBDF_USE_SIMD)
    target_compile_definitions(fastbdf INTERFACE FASTBDF_USE_SIMD=0)
endif()
target_include_directories(fastbdf INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")

install(TARGETS fastbdf EXPORT fastbdfTargets)
if(FASTBDF_BUILD_MODULES)
    include(modules/fastbdf-module.cmake)
endif()
install(DIRECTORY include/fastbdf DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(FILES LICENSE DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/fastbdf")
set(fastbdf_cmake_dir "${CMAKE_INSTALL_LIBDIR}/cmake/fastbdf")
install(EXPORT fastbdfTargets NAMESPACE fastbdf::
    DESTINATION "${fastbdf_cmake_dir}")
install(FILES modules/fastbdfConfig.cmake modules/fastbdf-module.cmake modules/fastbdf.cppm
    DESTINATION "${fastbdf_cmake_dir}")
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/fastbdfConfigVersion.cmake"
    COMPATIBILITY SameMajorVersion ARCH_INDEPENDENT)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/fastbdfConfigVersion.cmake"
    DESTINATION "${fastbdf_cmake_dir}")

if(FASTBDF_TESTS OR FASTBDF_INTEROP OR FASTBDF_BIOSIG OR FASTBDF_MNE OR FASTBDF_BENCHMARKS)
    enable_testing()
endif()
if(FASTBDF_TESTS OR FASTBDF_INTEROP OR FASTBDF_BIOSIG OR FASTBDF_MNE)
    add_subdirectory(tests)
endif()
if(FASTBDF_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()
