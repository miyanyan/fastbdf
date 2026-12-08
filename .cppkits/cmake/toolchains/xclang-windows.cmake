# vcpkg calls the triplet MinGW, but CMake's platform is Windows.
# xclang does not override CMAKE_SYSTEM_NAME for a native Windows target.
set(CMAKE_SYSTEM_NAME Windows)
set(XCLANG_TARGET x86_64-w64-mingw32)
include("$ENV{CPPKITS_XCLANG_TOOLCHAIN}")
