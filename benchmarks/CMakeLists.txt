find_package(benchmark CONFIG REQUIRED)
find_package(unofficial-EDFlib CONFIG REQUIRED)

add_executable(fastbdf_bench bench.cpp)
target_include_directories(fastbdf_bench PRIVATE "${PROJECT_SOURCE_DIR}/tests/include")
target_link_libraries(fastbdf_bench PRIVATE fastbdf::fastbdf benchmark::benchmark EDFlib)
add_test(NAME bench COMMAND fastbdf_bench)
set_tests_properties(bench PROPERTIES LABELS benchmark FAIL_REGULAR_EXPRESSION "ERROR OCCURRED:")

# Compile the same workloads against another revision without falling back to
# any headers from this checkout if the baseline lacks a file.
set(FASTBDF_BASELINE_INCLUDE_DIR "" CACHE PATH "Another fastbdf include directory for paired benchmarks")
if(FASTBDF_BASELINE_INCLUDE_DIR)
    add_executable(fastbdf_bench_base EXCLUDE_FROM_ALL bench.cpp)
    target_compile_features(fastbdf_bench_base PRIVATE cxx_std_20)
    target_include_directories(fastbdf_bench_base PRIVATE
        "${FASTBDF_BASELINE_INCLUDE_DIR}" "${PROJECT_SOURCE_DIR}/tests/include")
    target_link_libraries(fastbdf_bench_base PRIVATE benchmark::benchmark EDFlib)
    if(NOT FASTBDF_USE_SIMD)
        target_compile_definitions(fastbdf_bench_base PRIVATE FASTBDF_USE_SIMD=0)
    endif()
endif()

add_executable(fastbdf_writer_bench writer_workloads.cpp)
target_include_directories(fastbdf_writer_bench PRIVATE "${PROJECT_SOURCE_DIR}/tests/include")
target_link_libraries(fastbdf_writer_bench PRIVATE fastbdf::fastbdf)

if(FASTBDF_MNE)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_executable(fastbdf_mne_bench mne_bench.cpp)
    target_link_libraries(fastbdf_mne_bench PRIVATE fastbdf::fastbdf benchmark::benchmark)
    add_test(NAME mne_bench COMMAND Python3::Interpreter
        "${CMAKE_CURRENT_SOURCE_DIR}/mne_bench.py" $<TARGET_FILE:fastbdf_mne_bench>)

    set(results "${PROJECT_BINARY_DIR}/results")
    file(MAKE_DIRECTORY "${results}")
    set(FASTBDF_BENCHMARK_DATA "" CACHE PATH "Directory containing the Sleep-EDF and BioSemi benchmark recordings")
    set(library_files)
    set(mne_files)
    if(FASTBDF_BENCHMARK_DATA)
        set(psg "${FASTBDF_BENCHMARK_DATA}/SC4001E0-PSG-complete.edf")
        set(biosemi "${FASTBDF_BENCHMARK_DATA}/sub-001_task-26ByBiosemi_eeg.bdf")
        foreach(path IN ITEMS "${psg}" "${biosemi}")
            if(NOT EXISTS "${path}")
                message(FATAL_ERROR "Benchmark input does not exist: ${path}")
            endif()
        endforeach()
        set(library_files --file "${psg}" --file "${biosemi}")
        set(mne_files --file "${biosemi}")
    endif()

    foreach(run IN ITEMS reads repeat)
        add_test(NAME python_libraries_${run} COMMAND Python3::Interpreter
            "${CMAKE_CURRENT_SOURCE_DIR}/library_reads.py" --include-mapped --repeats 9 --windows 240
            --seed 2026 ${library_files} --json "${results}/python-${run}.json")
    endforeach()
    add_test(NAME native_edflib COMMAND fastbdf_bench 1000
        "--benchmark_filter=^(fastbdf|EDFlib)/(write|scan_single|scan_all|full_window|random_windows|random_request_p95|first_screen_p95)/"
        --benchmark_min_warmup_time=0.1 --benchmark_min_time=0.15s --benchmark_repetitions=7
        --benchmark_enable_random_interleaving=true --benchmark_display_aggregates_only=true
        "--benchmark_out=${results}/native.json" --benchmark_out_format=json)
    set_tests_properties(native_edflib PROPERTIES FAIL_REGULAR_EXPRESSION "ERROR OCCURRED:")
    add_test(NAME python_mne COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/python_bench.py" ${mne_files})
    set_tests_properties(python_libraries_reads python_libraries_repeat native_edflib python_mne mne_bench
        PROPERTIES LABELS "benchmark;comparison" RUN_SERIAL TRUE)
endif()
