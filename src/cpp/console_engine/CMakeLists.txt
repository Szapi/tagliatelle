setup_lib_main(
    EVENT_CLASS_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/EventClassDefinition.hpp"
    TARGET_SUFFIX _console_engine
    OUTPUT_TARGETS CONSOLE_ENGINE_LIB_TARGETS
)

# Create the executable
add_executable(console_engine
    Main.cpp
)

# Link against the lib_main static library
target_link_libraries(console_engine PRIVATE ${CONSOLE_ENGINE_LIB_TARGETS})

target_include_directories(console_engine PRIVATE 
    ${lib_main_src_dir}
    ${CMAKE_CURRENT_SOURCE_DIR}
)
