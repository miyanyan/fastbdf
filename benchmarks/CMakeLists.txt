find_package(benchmark CONFIG REQUIRED)
find_package(unofficial-EDFlib CONFIG REQUIRED)

add_executable(fastbdf_bench bench.cpp)
target_include_directories(fastbdf_bench PRIVATE "${PROJECT_SOURCE_DIR}/tests/include")
target_link_libraries(fastbdf_bench PRIVATE fastbdf::fastbdf benchmark::benchmark EDFlib)
add_test(NAME bench COMMAND fastbdf_bench)
set_tests_properties(bench PROPERTIES LABELS benchmark FAIL_REGULAR_EXPRESSION "ERROR OCCURRED:")

add_executable(fastbdf_writer_bench writer_workloads.cpp)
target_include_directories(fastbdf_writer_bench PRIVATE "${PROJECT_SOURCE_DIR}/tests/include")
target_link_libraries(fastbdf_writer_bench PRIVATE fastbdf::fastbdf)

if(FASTBDF_MNE)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_executable(fastbdf_mne_bench mne_bench.cpp)
    target_link_libraries(fastbdf_mne_bench PRIVATE fastbdf::fastbdf benchmark::benchmark)
    add_test(NAME mne_bench COMMAND Python3::Interpreter
        "${CMAKE_CURRENT_SOURCE_DIR}/mne_bench.py" $<TARGET_FILE:fastbdf_mne_bench>)
    set_tests_properties(mne_bench PROPERTIES LABELS benchmark)
endif()
