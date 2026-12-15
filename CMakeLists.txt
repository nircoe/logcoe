cmake_minimum_required(VERSION 3.22)
project(logcoe VERSION 0.1.1 LANGUAGES CXX)

if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "${CMAKE_BINARY_DIR}/install" CACHE PATH "Default install path" FORCE)
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
include(cmake/logcoe_config.cmake)

option(LOGCOE_BUILD_TESTS "Build the logcoe test suite" OFF)
set(LOGCOE_STRIP_CONFIGS "" CACHE STRING "Configs (semicolon list) where logcoe compiles to no-op stubs")

# $<CONFIG:> takes a comma list, the cache variable is a semicolon list.
# $<CONFIG:> with an empty list is 1 when the build has no config name, so skip it.
if(LOGCOE_STRIP_CONFIGS)
    string(REPLACE ";" "," logcoe_strip_config_list "${LOGCOE_STRIP_CONFIGS}")
    set(logcoe_is_stripped "$<CONFIG:${logcoe_strip_config_list}>")
else()
    set(logcoe_is_stripped 0)
endif()

add_library(logcoe STATIC src/logcoe.cpp)

target_compile_definitions(logcoe
    PRIVATE
        $<${logcoe_is_stripped}:LOGCOE_STRIP>
)

target_include_directories(logcoe
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

target_compile_features(logcoe INTERFACE cxx_std_23)

logcoe_enable_strict_warnings(logcoe)

if(MINGW)
    target_link_options(logcoe INTERFACE -static-libgcc -static-libstdc++ -static)
endif()

if(LOGCOE_BUILD_TESTS)
    logcoe_fetch_testcoe()
    add_subdirectory(tests)
endif()

install(TARGETS logcoe
    EXPORT logcoe-targets
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
    RUNTIME DESTINATION bin
    INCLUDES DESTINATION include
)

install(FILES include/logcoe.hpp
    DESTINATION include
)

install(EXPORT logcoe-targets
    FILE logcoe-targets.cmake
    DESTINATION lib/cmake/logcoe
)
