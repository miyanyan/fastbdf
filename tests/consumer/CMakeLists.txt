cmake_minimum_required(VERSION 3.25)
project(fastbdf_consumer LANGUAGES CXX)

find_package(fastbdf 0.0.1 CONFIG REQUIRED)
add_executable(roundtrip roundtrip.cpp)
target_link_libraries(roundtrip PRIVATE fastbdf::fastbdf)
set_target_properties(roundtrip PROPERTIES CXX_EXTENSIONS OFF)

enable_testing()
add_test(NAME roundtrip COMMAND roundtrip)
