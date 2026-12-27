setup_lib_main(
    EVENT_CLASS_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/TestEventClass.hpp"
    TARGET_SUFFIX _tests
    OUTPUT_TARGET TESTS_LIB_TARGET
)

add_executable(tests
    ApiTest.cpp
    AttributeCodecTest.cpp
    AutoVectorTest.cpp
    EngineTest.cpp
    EventPoolTest.cpp
    IcuTest.cpp
    PagedArrayTest.cpp
    StableTextBufferTest.cpp
    TrivialTextStorageTest.cpp
    UnicodeTest.cpp
    UtilsTest.cpp
    WordDictionaryTest.cpp
)
target_link_libraries(tests PRIVATE Catch2::Catch2WithMain ICU::uc ${TESTS_LIB_TARGET})

# Unlike clients, the tests need access to the internals of lib_main
target_include_directories(tests PUBLIC ../lib_main)
target_compile_definitions(tests PRIVATE TAGLIATELLE_EVENT_CLASS_HEADER="${CMAKE_CURRENT_SOURCE_DIR}/TestEventClass.hpp")

include(CTest)
include(Catch)
catch_discover_tests(tests)
