cmake_minimum_required(VERSION 3.28)
if(NOT TARGET fastbdf::module)
    add_library(fastbdf_module STATIC)
    add_library(fastbdf::module ALIAS fastbdf_module)
    set_target_properties(fastbdf_module PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_link_libraries(fastbdf_module PUBLIC fastbdf::fastbdf)
    target_sources(fastbdf_module PUBLIC FILE_SET CXX_MODULES
        BASE_DIRS "${CMAKE_CURRENT_LIST_DIR}" FILES "${CMAKE_CURRENT_LIST_DIR}/fastbdf.cppm")
endif()
