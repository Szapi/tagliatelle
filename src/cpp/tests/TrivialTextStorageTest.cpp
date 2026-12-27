#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>
#include <vector>

#include "TrivialTextStorage.hpp"

TEST_CASE("TrivialTextStorage never moves short strings", "[TrivialTextStorage]")
{
    tagl::TrivialTextStorage storage;
    std::vector<std::string_view> views;
    for (int i = 0; i < 1000; ++i)
        views.push_back(storage.Store(std::to_string(i)));

    const char* const first = views.front().data();
    CHECK(storage.Store("last").data() != first);
    for (int i = 0; i < 1000; ++i)
        REQUIRE(views[i] == std::to_string(i));
}
