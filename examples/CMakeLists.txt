cmake_minimum_required(VERSION 3.25)
project(fastbdf_quickstart LANGUAGES CXX)

add_subdirectory(.. fastbdf-core EXCLUDE_FROM_ALL)
add_executable(quickstart quickstart.cpp)
target_link_libraries(quickstart PRIVATE fastbdf::fastbdf)
set_target_properties(quickstart PROPERTIES CXX_EXTENSIONS OFF)

enable_testing()
add_test(NAME quickstart COMMAND quickstart)
