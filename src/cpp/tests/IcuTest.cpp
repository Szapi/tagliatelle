#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "unicode/ubrk.h"
#include "unicode/ustring.h"

// Checks that ICU is built with everything that is needed here, including its data

namespace
{

    std::u16string ToUtf16(const std::string_view utf8, int32_t& replacedCount)
    {
        std::u16string utf16(utf8.size(), u'\0'); // Never needs more code units than UTF-8
        int32_t length = 0;
        auto error = U_ZERO_ERROR;
        u_strFromUTF8WithSub(utf16.data(), static_cast<int32_t>(utf16.size()), &length,
                             utf8.data(), static_cast<int32_t>(utf8.size()), 0xFFFD, &replacedCount, &error);
        REQUIRE(U_SUCCESS(error));
        utf16.resize(length);
        return utf16;
    }

    std::u16string ToLower(const std::u16string_view text)
    {
        std::u16string lower(text.size() * 3, u'\0');
        auto error = U_ZERO_ERROR;
        const auto length = u_strToLower(lower.data(), static_cast<int32_t>(lower.size()),
                                         text.data(), static_cast<int32_t>(text.size()), "", &error);
        REQUIRE(U_SUCCESS(error));
        lower.resize(length);
        return lower;
    }

    std::vector<int32_t> GraphemeBoundaries(const std::u16string_view text)
    {
        auto error = U_ZERO_ERROR;
        const std::unique_ptr<UBreakIterator, decltype([](UBreakIterator* it) { ubrk_close(it); })> it{
            ubrk_open(UBRK_CHARACTER, "", text.data(), static_cast<int32_t>(text.size()), &error)
        };
        REQUIRE(error == U_ZERO_ERROR); // There would be a warning if ICU had to fall back to something else

        std::vector<int32_t> boundaries;
        for (auto pos = ubrk_first(it.get()); pos != UBRK_DONE; pos = ubrk_next(it.get()))
            boundaries.push_back(pos);
        return boundaries;
    }

} // namespace

TEST_CASE("ICU converts UTF-8 to UTF-16", "[ICU]")
{
    int32_t replacedCount = 0;
    CHECK(ToUtf16("\xC3\xA1rv\xC3\xADz \xF0\x9F\x8D\x9D", replacedCount) == u"\u00E1rv\u00EDz \U0001F35D");
    CHECK(replacedCount == 0);
    CHECK(ToUtf16("a\xFF" "b\xC3", replacedCount) == u"a\uFFFDb\uFFFD");
    CHECK(replacedCount == 2);
}

TEST_CASE("ICU converts text to lowercase", "[ICU]")
{
    CHECK(ToLower(u"TAGLIATELLE \u00C1RV\u00CDZ \u0416") == u"tagliatelle \u00E1rv\u00EDz \u0436");
    CHECK(ToLower(u"\u039F\u0394\u039F\u03A3") == u"\u03BF\u03B4\u03BF\u03C2"); // Final sigma
}

TEST_CASE("ICU finds grapheme boundaries", "[ICU]")
{
    CHECK(GraphemeBoundaries(u"abc") == std::vector{0, 1, 2, 3});
    CHECK(GraphemeBoundaries(u"a\u0301b") == std::vector{0, 2, 3});     // Combining accent
    CHECK(GraphemeBoundaries(u"\r\nx") == std::vector{0, 2, 3});
    CHECK(GraphemeBoundaries(u"\U0001F1ED\U0001F1FA!") == std::vector{0, 4, 5}); // Flag: two surrogate pairs
    CHECK(GraphemeBoundaries(u"\U0001F468\u200D\U0001F469\u200D\U0001F467") == std::vector{0, 8}); // Family emoji
}
