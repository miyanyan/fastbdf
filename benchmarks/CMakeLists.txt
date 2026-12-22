find_package(benchmark CONFIG REQUIRED)
find_package(unofficial-EDFlib CONFIG REQUIRED)

add_executable(fastbdf_bench bench.cpp)
target_include_directories(fastbdf_bench PRIVATE "${PROJECT_SOURCE_DIR}/tools/include")
target_link_libraries(fastbdf_bench PRIVATE fastbdf::fastbdf benchmark::benchmark EDFlib)

find_path(BIOSIG_INCLUDE biosig.h)
find_library(BIOSIG_LIBRARY biosig)
if(BIOSIG_INCLUDE AND BIOSIG_LIBRARY)
    target_compile_definitions(fastbdf_bench PRIVATE WITH_BIOSIG)
    target_include_directories(fastbdf_bench PRIVATE "${BIOSIG_INCLUDE}")
    target_link_libraries(fastbdf_bench PRIVATE "${BIOSIG_LIBRARY}")
else()
    message(STATUS "BioSig development files unavailable. Public reads will omit BioSig.")
endif()

add_executable(reader_replay EXCLUDE_FROM_ALL reader_replay.cpp)
target_include_directories(reader_replay PRIVATE "${PROJECT_SOURCE_DIR}/tools/include")
target_link_libraries(reader_replay PRIVATE fastbdf::fastbdf)
set_target_properties(reader_replay PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<1:${PROJECT_BINARY_DIR}/bin>")

add_executable(fastbdf_writer_bench writer_workloads.cpp)
target_include_directories(fastbdf_writer_bench PRIVATE "${PROJECT_SOURCE_DIR}/tools/include")
target_link_libraries(fastbdf_writer_bench PRIVATE fastbdf::fastbdf)

add_executable(native_io EXCLUDE_FROM_ALL native_io.cpp)
target_link_libraries(native_io PRIVATE fastbdf::fastbdf EDFlib)

add_executable(fastbdf_mne_bench EXCLUDE_FROM_ALL mne_bench.cpp)
target_link_libraries(fastbdf_mne_bench PRIVATE fastbdf::fastbdf benchmark::benchmark)

# Pixi uses the same paths with single- and multi-configuration generators.
set_target_properties(fastbdf_bench fastbdf_mne_bench PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "$<1:${PROJECT_BINARY_DIR}/bin>")
