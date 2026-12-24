## lib_main template: setup_lib_main function
##
## Usage:
##   setup_lib_main(
##       EVENT_CLASS_HEADER <path_to_header>
##       [TARGET_SUFFIX <suffix>]
##       [OUTPUT_TARGETS <var_name>]
##   )
function(setup_lib_main)
    set(options)
    set(one_value_args EVENT_CLASS_HEADER TARGET_SUFFIX OUTPUT_TARGETS)
    set(multi_value_args)

    cmake_parse_arguments(ARG "${options}" "${one_value_args}" "${multi_value_args}" ${ARGN})

    if(NOT DEFINED ARG_EVENT_CLASS_HEADER OR ARG_EVENT_CLASS_HEADER STREQUAL "")
        message(FATAL_ERROR "setup_lib_main: EVENT_CLASS_HEADER is required")
    endif()

    if(NOT EXISTS "${ARG_EVENT_CLASS_HEADER}")
        message(FATAL_ERROR "setup_lib_main: EVENT_CLASS_HEADER file not found: ${ARG_EVENT_CLASS_HEADER}")
    endif()

    # Build target names
    set(target_suffix "${ARG_TARGET_SUFFIX}")
    set(shared_target "tagliatelle${target_suffix}")
    set(static_target "tagliatelle${target_suffix}_static")
    set(reflect_target "reflect_api_types${target_suffix}")

    # Source files (absolute)
    set(TAGLIATELLE_SOURCES
        ${lib_main_src_dir}/Engine.cpp
        ${lib_main_src_dir}/StaticAssertions.cpp
    )

    add_library(${shared_target} SHARED
        ${TAGLIATELLE_SOURCES}
        ${lib_main_src_dir}/tagliatelle_api.cpp
    )

    add_library(${static_target} STATIC
        ${TAGLIATELLE_SOURCES}
    )

    foreach(target ${shared_target} ${static_target})
        set_target_properties(${target} PROPERTIES
            VERSION ${PROJECT_VERSION}
            CXX_VISIBILITY_PRESET hidden
            VISIBILITY_INLINES_HIDDEN ON
        )

        target_include_directories(${target} PUBLIC
            $<BUILD_INTERFACE:${lib_main_src_dir}>
            $<INSTALL_INTERFACE:include>
        )

        target_compile_definitions(${target} PRIVATE TAGLIATELLE_EVENT_CLASS_HEADER="${ARG_EVENT_CLASS_HEADER}")
    endforeach()

    set_target_properties(${shared_target} PROPERTIES SOVERSION 1)
    target_compile_definitions(${shared_target} PRIVATE TAGLIATELLE_EXPORTS)

    add_executable(${reflect_target} ${lib_main_src_dir}/_ReflectApiTypes.cpp)
    target_include_directories(${reflect_target} PRIVATE ${lib_main_src_dir})
    target_compile_definitions(${reflect_target} PRIVATE TAGLIATELLE_EVENT_CLASS_HEADER="${ARG_EVENT_CLASS_HEADER}")

    set(generated_header_dir "${CMAKE_BINARY_DIR}/lib_main${target_suffix}/incl")
    set(generated_header "${generated_header_dir}/ReflectedApiTypes.h")

    add_custom_command(OUTPUT ${generated_header}
        DEPENDS ${reflect_target}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${generated_header_dir}
        COMMAND ${CMAKE_BINARY_DIR}/bin/${reflect_target}.exe > ${generated_header}
    )

    add_custom_target(GeneratedHeaders${target_suffix} DEPENDS ${generated_header})
    add_dependencies(${shared_target} GeneratedHeaders${target_suffix})

    if(DEFINED ARG_OUTPUT_TARGETS)
        set(${ARG_OUTPUT_TARGETS} ${shared_target} ${static_target} PARENT_SCOPE)
    endif()
endfunction()
