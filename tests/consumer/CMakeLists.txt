cmake_minimum_required(VERSION 3.25)
project(fastbdf_consumer LANGUAGES CXX)

find_package(fastbdf CONFIG REQUIRED)
add_executable(roundtrip roundtrip.cpp)
target_link_libraries(roundtrip PRIVATE fastbdf::fastbdf)
set_target_properties(roundtrip PROPERTIES CXX_EXTENSIONS OFF)

enable_testing()
add_test(NAME roundtrip COMMAND roundtrip)

if(WIN32)
    target_sources(roundtrip PRIVATE windows_headers.cpp)
endif()

if(MSVC AND NOT WINDOWS_STORE)
    # Check UWP API availability and linking without running a packaged app.
    add_executable(roundtrip_uwp roundtrip.cpp)
    target_compile_definitions(roundtrip_uwp PRIVATE WINAPI_FAMILY=WINAPI_FAMILY_APP)
    target_link_libraries(roundtrip_uwp PRIVATE fastbdf::fastbdf WindowsApp)
    target_link_options(roundtrip_uwp PRIVATE /APPCONTAINER)
endif()
