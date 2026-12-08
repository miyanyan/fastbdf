cmake_minimum_required(VERSION 3.31)
project(modern-cpp-starter VERSION 0.1.0 LANGUAGES CXX)

find_package(fmt CONFIG REQUIRED)
add_executable(example src/main.cpp)
target_compile_features(example PRIVATE cxx_std_20)
target_link_libraries(example PRIVATE fmt::fmt)
set_target_properties(example PROPERTIES
    OUTPUT_NAME "${PROJECT_NAME}"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")

enable_testing()
add_test(NAME ${PROJECT_NAME} COMMAND example)
