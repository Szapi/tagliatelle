setup_lib_main(
    EVENT_CLASS_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/EventClassDefinition.hpp"
    TARGET_SUFFIX _console_engine
    OUTPUT_TARGET CONSOLE_ENGINE_LIB_TARGET
)

# Create the executable
add_executable(console_engine
    Main.cpp
)

# Link against the lib_main static library
target_link_libraries(console_engine PRIVATE ${CONSOLE_ENGINE_LIB_TARGET})

target_include_directories(console_engine PRIVATE 
    ${CMAKE_CURRENT_SOURCE_DIR}
)
