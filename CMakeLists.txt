cmake_minimum_required(VERSION 3.25)
option(FASTBDF_TESTS "Build native GoogleTest tests" OFF)
option(FASTBDF_INTEROP "Build EDFlib differential tests" OFF)
option(FASTBDF_BIOSIG "Build BioSig differential tests" OFF)
option(FASTBDF_BENCHMARKS "Build native Google Benchmark workloads" OFF)
option(FASTBDF_MNE "Build Python/MNE comparison tools" OFF)
option(FASTBDF_USE_SIMD "Use SIMD sample codec instructions available on the compilation target" ON)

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

project(fastbdf VERSION 0.0.1
    DESCRIPTION "Header-only C++20 EDF and BDF signal I/O"
    HOMEPAGE_URL "https://github.com/miyanyan/fastbdf"
    LANGUAGES CXX)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

add_library(fastbdf INTERFACE)
add_library(fastbdf::fastbdf ALIAS fastbdf)
target_compile_features(fastbdf INTERFACE cxx_std_20)
if(NOT FASTBDF_USE_SIMD)
    target_compile_definitions(fastbdf INTERFACE FASTBDF_USE_SIMD=0)
endif()
target_sources(fastbdf INTERFACE
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
        include/fastbdf/fastbdf.hpp
        include/fastbdf/matrix_view.hpp
        include/fastbdf/reader.hpp
        include/fastbdf/types.hpp
        include/fastbdf/writer.hpp
        include/fastbdf/detail/edflib_limits.hpp
        include/fastbdf/detail/file_source.hpp
        include/fastbdf/detail/header_layout.hpp
        include/fastbdf/detail/read_header.hpp
        include/fastbdf/detail/sample_codec.hpp
        include/fastbdf/detail/sample_simd.hpp
        include/fastbdf/detail/tal.hpp
        include/fastbdf/detail/time.hpp
        include/fastbdf/detail/write_header.hpp)

install(TARGETS fastbdf EXPORT fastbdfTargets
    FILE_SET HEADERS DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(FILES LICENSE DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/fastbdf")
set(fastbdf_cmake_dir "${CMAKE_INSTALL_LIBDIR}/cmake/fastbdf")
install(EXPORT fastbdfTargets NAMESPACE fastbdf:: FILE fastbdfConfig.cmake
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
