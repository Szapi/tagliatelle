# Not a test: run it manually, using a Release build
add_executable(benchmarks AutoVectorBenchmark.cpp)

if(MINGW)
    target_link_libraries(benchmarks PRIVATE stdc++exp) # std::print
endif()
