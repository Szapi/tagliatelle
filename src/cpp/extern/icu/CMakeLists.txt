## ICU4C, for Unicode text processing: https://github.com/unicode-org/icu
##
## ICU has no CMake support, so this builds the necessary parts of its official source release:
##   ICU::uc    The common library: UTF conversion, case mapping, text segmentation, etc.
##
## The source is downloaded when CMake is first run. To use a local copy (e.g. to work offline),
## set FETCHCONTENT_SOURCE_DIR_ICU to the 'icu' folder of the extracted source release.
##
## The Unicode data is linked into the library, so there is nothing to deploy. The full data is more than 30 MB,
## so only the items in ICU_DATA_ITEMS are included. Conversion between UTFs and case mapping need no data.

set(ICU_VERSION 79.1)
set(ICU_SHA256 06fa63ecb521048f8082f12ad988f6b678d90cbd88aafce24cbc94902b191d99)

# Run "icupkg -l" on the full data file to list all items
set(ICU_DATA_ITEMS
    brkitr/root.res # Lists the rules of text segmentation
    brkitr/char.brk # Grapheme clusters
)

include(FetchContent)
FetchContent_Declare(ICU
    URL https://github.com/unicode-org/icu/releases/download/release-${ICU_VERSION}/icu4c-${ICU_VERSION}-sources.tgz
    URL_HASH SHA256=${ICU_SHA256}
    DOWNLOAD_EXTRACT_TIMESTAMP OFF
)
FetchContent_MakeAvailable(ICU)

set(icu_src ${icu_SOURCE_DIR}/source)
string(REGEX MATCH "^[0-9]+" icu_major ${ICU_VERSION})
set(icu_data_name icudt${icu_major}l) # 'l' stands for little-endian

# ICU is not written for the language settings of this project
set(CMAKE_CXX_FLAGS "")
set(CMAKE_CXX_STANDARD 17)

# ----------------------------------------------------------------
# Code of the common library

file(STRINGS ${icu_src}/common/sources.txt icu_common_sources)
list(TRANSFORM icu_common_sources STRIP)
list(TRANSFORM icu_common_sources PREPEND ${icu_src}/common/)

add_library(icu_common OBJECT EXCLUDE_FROM_ALL ${icu_common_sources})
target_include_directories(icu_common SYSTEM PUBLIC ${icu_src}/common)
target_compile_definitions(icu_common
    PUBLIC  U_STATIC_IMPLEMENTATION U_CHARSET_IS_UTF8=1
    PRIVATE U_COMMON_IMPLEMENTATION
)
target_compile_options(icu_common PRIVATE -w)

# ----------------------------------------------------------------
# icupkg: ICU's own tool to extract the necessary data

add_executable(icupkg EXCLUDE_FROM_ALL
    ${icu_src}/tools/icupkg/icupkg.cpp
    ${icu_src}/tools/toolutil/filestrm.cpp
    ${icu_src}/tools/toolutil/package.cpp
    ${icu_src}/tools/toolutil/pkg_icu.cpp
    ${icu_src}/tools/toolutil/pkgitems.cpp
    ${icu_src}/tools/toolutil/swapimpl.cpp
    ${icu_src}/tools/toolutil/toolutil.cpp
    ${icu_src}/tools/toolutil/uoptions.cpp
    ${icu_src}/tools/toolutil/uparse.cpp
    # Dependencies of swapimpl.cpp
    ${icu_src}/i18n/scriptset.cpp
    ${icu_src}/i18n/ucln_in.cpp
    ${icu_src}/i18n/uspoof.cpp
    ${icu_src}/i18n/uspoof_impl.cpp
    # The tool itself needs no data
    ${icu_src}/stubdata/stubdata.cpp
)
target_include_directories(icupkg PRIVATE ${icu_src}/tools/toolutil ${icu_src}/i18n)
target_compile_definitions(icupkg PRIVATE U_TOOLUTIL_IMPLEMENTATION U_I18N_IMPLEMENTATION)
target_compile_options(icupkg PRIVATE -w)
target_link_libraries(icupkg PRIVATE icu_common)

# ----------------------------------------------------------------
# Common library, including its data

set(icu_full_data ${icu_src}/data/in/${icu_data_name}.dat)
set(icu_data_dir ${CMAKE_CURRENT_BINARY_DIR}/data)
set(icu_data ${icu_data_dir}/${icu_data_name}.dat) # The name of the file matters to icupkg
set(icu_item_list ${CMAKE_CURRENT_BINARY_DIR}/data_items.txt)

list(JOIN ICU_DATA_ITEMS "\n" icu_item_lines)
file(CONFIGURE OUTPUT ${icu_item_list} CONTENT "@icu_item_lines@\n" @ONLY)

add_custom_command(OUTPUT ${icu_data}
    DEPENDS icupkg ${icu_full_data} ${icu_item_list}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${icu_data_dir}/items
    COMMAND icupkg -x ${icu_item_list} -d ${icu_data_dir}/items ${icu_full_data}
    # root.res also refers to rules and dictionaries (3 MB) that are not needed here
    COMMAND icupkg --ignore-deps -a ${icu_item_list} -s ${icu_data_dir}/items new ${icu_data}
    VERBATIM
)

add_library(icu_uc STATIC EXCLUDE_FROM_ALL $<TARGET_OBJECTS:icu_common> IcuData.cpp)
target_include_directories(icu_uc SYSTEM PUBLIC ${icu_src}/common)
target_compile_definitions(icu_uc
    PUBLIC  $<TARGET_PROPERTY:icu_common,INTERFACE_COMPILE_DEFINITIONS>
    PRIVATE ICU_DATA_FILE="${icu_data}"
)
set_target_properties(icu_uc PROPERTIES CXX_STANDARD 26) # For #embed
set_source_files_properties(IcuData.cpp PROPERTIES OBJECT_DEPENDS ${icu_data})
add_library(ICU::uc ALIAS icu_uc)
