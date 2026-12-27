cmake_minimum_required(VERSION 3.25) # For C++26
project(Tagliatelle VERSION 1.0.0 LANGUAGES CXX)

# Set C++ standard
set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_FLAGS "-freflection -fconcepts-diagnostics-depth=100")


# Set output directories
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# Enable debug macros for debug builds
if(CMAKE_BUILD_TYPE STREQUAL "Debug" OR CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
    add_compile_definitions(ENABLE_DEBUG_MACROS)
endif()

add_compile_definitions(ENFORCE_PAGED_ARRAY_PAGE_SIZE_CONSTRAINT)

# Global include dirs
include_directories(utils)

set(lib_main_src_dir ${CMAKE_CURRENT_LIST_DIR}/lib_main)

# Add subdirectories
add_subdirectory(extern/Catch2)
add_subdirectory(extern/icu)
add_subdirectory(lib_main)
add_subdirectory(console_engine)
add_subdirectory(tests)
add_subdirectory(benchmarks)
