## lib_main template: setup_lib_main function
##
## Builds lib_main specialized on one event class, as a single library:
## static by default, or shared (DLL) if SHARED is given.
## Clients can only use the C API of the library: the headers in lib_main/include, and the
## generated ReflectedApiTypes.h that contains the types of the event class.
##
## Usage:
##   setup_lib_main(
##       EVENT_CLASS_HEADER <path_to_header>
##       [SHARED]
##       [TARGET_SUFFIX <suffix>]
##       [OUTPUT_TARGET <var_name>]
##   )
function(setup_lib_main)
    set(options SHARED)
    set(one_value_args EVENT_CLASS_HEADER TARGET_SUFFIX OUTPUT_TARGET)
    set(multi_value_args)

    cmake_parse_arguments(ARG "${options}" "${one_value_args}" "${multi_value_args}" ${ARGN})

    if(DEFINED ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "setup_lib_main: unknown arguments: ${ARG_UNPARSED_ARGUMENTS}")
    endif()

    if(NOT DEFINED ARG_EVENT_CLASS_HEADER OR ARG_EVENT_CLASS_HEADER STREQUAL "")
        message(FATAL_ERROR "setup_lib_main: EVENT_CLASS_HEADER is required")
    endif()

    if(NOT EXISTS "${ARG_EVENT_CLASS_HEADER}")
        message(FATAL_ERROR "setup_lib_main: EVENT_CLASS_HEADER file not found: ${ARG_EVENT_CLASS_HEADER}")
    endif()

    # Build target names
    set(target_suffix "${ARG_TARGET_SUFFIX}")
    set(lib_target "tagliatelle${target_suffix}")
    set(reflect_target "reflect_api_types${target_suffix}")
    set(headers_target "GeneratedHeaders${target_suffix}")

    set(public_include_dir "${lib_main_src_dir}/include")
    set(generated_header_dir "${CMAKE_BINARY_DIR}/lib_main${target_suffix}/incl")
    set(generated_header "${generated_header_dir}/ReflectedApiTypes.h")

    # Generate the C API types of the event class
    add_executable(${reflect_target} ${lib_main_src_dir}/_ReflectApiTypes.cpp)
    target_include_directories(${reflect_target} PRIVATE ${public_include_dir} ${lib_main_src_dir})
    target_compile_definitions(${reflect_target} PRIVATE TAGLIATELLE_EVENT_CLASS_HEADER="${ARG_EVENT_CLASS_HEADER}")

    add_custom_command(OUTPUT ${generated_header}
        DEPENDS ${reflect_target}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${generated_header_dir}
        COMMAND $<TARGET_FILE:${reflect_target}> > ${generated_header}
    )

    add_custom_target(${headers_target} DEPENDS ${generated_header})

    # Source files (absolute)
    set(TAGLIATELLE_SOURCES
        ${lib_main_src_dir}/Engine.cpp
        ${lib_main_src_dir}/EventPool.cpp
        ${lib_main_src_dir}/StaticAssertions.cpp
        ${lib_main_src_dir}/tagliatelle_api.cpp
        ${lib_main_src_dir}/Unicode.cpp
    )

    if(ARG_SHARED)
        add_library(${lib_target} SHARED ${TAGLIATELLE_SOURCES})
        set_target_properties(${lib_target} PROPERTIES
            VERSION ${PROJECT_VERSION}
            SOVERSION 1
        )
        target_compile_definitions(${lib_target} PRIVATE TAGLIATELLE_EXPORTS)
    else()
        add_library(${lib_target} STATIC ${TAGLIATELLE_SOURCES})
        # PUBLIC: clients must not expect DLL imports either
        target_compile_definitions(${lib_target} PUBLIC TAGLIATELLE_STATIC)
    endif()

    set_target_properties(${lib_target} PROPERTIES
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )

    target_include_directories(${lib_target}
        PUBLIC
            $<BUILD_INTERFACE:${public_include_dir}>
            $<BUILD_INTERFACE:${generated_header_dir}>
            $<INSTALL_INTERFACE:include>
        PRIVATE
            ${lib_main_src_dir}
    )

    target_compile_definitions(${lib_target} PRIVATE TAGLIATELLE_EVENT_CLASS_HEADER="${ARG_EVENT_CLASS_HEADER}")
    target_link_libraries(${lib_target} PRIVATE ICU::uc)
    add_dependencies(${lib_target} ${headers_target})

    if(DEFINED ARG_OUTPUT_TARGET)
        set(${ARG_OUTPUT_TARGET} ${lib_target} PARENT_SCOPE)
    endif()
endfunction()
