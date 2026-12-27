#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

#include "Unicode.hpp"

using namespace std::string_view_literals;

namespace
{

    std::u16string ToUtf16(const std::string_view utf8)
    {
        std::u16string buffer;
        return std::u16string{tagl::ConvertToUtf16(utf8, buffer)};
    }

    // Returns the text unchanged if it is valid
    std::string Repair(std::string_view text)
    {
        std::string buffer{"previous content"};
        const auto original = text;
        const bool replaced = tagl::ReplaceInvalidUtf8(text, buffer);
        CHECK(replaced == (text.data() != original.data()));
        return std::string{text};
    }

    std::u16string_view Truncate(const std::u16string_view text, const std::size_t maxBytes)
    {
        return tagl::GraphemeTruncator{}.Truncate(text, maxBytes);
    }

} // namespace

TEST_CASE("ReplaceInvalidUtf8 only changes invalid sequences", "[Unicode]")
{
    CHECK(Repair("") == "");
    CHECK(Repair("plain") == "plain");
    CHECK(Repair("\xC3\xA1rv\xC3\xADz \xF0\x9F\x8D\x9D") == "\xC3\xA1rv\xC3\xADz \xF0\x9F\x8D\x9D");
    CHECK(Repair("a\0b"sv) == "a\0b"sv);

    CHECK(Repair("\xFF") == "\xEF\xBF\xBD");
    CHECK(Repair("a\xFF" "b\xE1rv") == "a\xEF\xBF\xBD" "b\xEF\xBF\xBDrv");
    CHECK(Repair("cut \xC3") == "cut \xEF\xBF\xBD");
    CHECK(Repair("\xC3\xA1\xFF\xC3\xAD") == "\xC3\xA1\xEF\xBF\xBD\xC3\xAD");
}

TEST_CASE("Repaired UTF-8 converts to the same text as the invalid one", "[Unicode]")
{
    // Truncated sequences, overlong encoding, encoded surrogate, out of range
    for (const auto text : {"\xE2\x82"sv, "\xF0\x9F\x8D"sv, "\xF0\x9F" "a"sv, "\xC0\xAF"sv, "\xED\xA0\x80"sv, "\xF5\x80\x80\x80"sv})
        CHECK(ToUtf16(Repair(text)) == ToUtf16(text));
}

TEST_CASE("ConvertToUtf16 converts valid and invalid text", "[Unicode]")
{
    CHECK(ToUtf16("") == u"");
    CHECK(ToUtf16("a\0b"sv) == u"a\0b"sv);
    CHECK(ToUtf16("\xC3\xA1 \xE2\x82\xAC \xF0\x9F\x8D\x9D") == u"\u00E1 \u20AC \U0001F35D");
    CHECK(ToUtf16("a\xFF") == u"a\uFFFD");

    std::u16string buffer;
    CHECK(tagl::ConvertToUtf16("long text", buffer) == u"long text");
    CHECK(tagl::ConvertToUtf16("short", buffer) == u"short");
}

TEST_CASE("Utf8Size matches the UTF-8 text", "[Unicode]")
{
    for (const auto text : {""sv, "abc"sv, "\xC3\xA1rv\xC3\xADz"sv, "\xE2\x82\xAC"sv, "x\xF0\x9F\x8D\x9Dy"sv, "\x7F\xC2\x80\xDF\xBF\xE0\xA0\x80"sv})
        CHECK(tagl::Utf8Size(ToUtf16(text)) == text.size());
}

TEST_CASE("GraphemeTruncator keeps texts that fit", "[Unicode]")
{
    CHECK(Truncate(u"", 2) == u"");
    CHECK(Truncate(u"abcd", 8) == u"abcd");
    CHECK(Truncate(u"abcd", 9) == u"abcd");
    CHECK(Truncate(u"abcd", 7) == u"abc");
    CHECK(Truncate(u"abcd", 6) == u"abc");
    CHECK(Truncate(u"abcd", 1) == u"");
}

TEST_CASE("GraphemeTruncator does not split graphemes", "[Unicode]")
{
    // Combining accent
    CHECK(Truncate(u"abe\u0301x", 6) == u"ab");
    CHECK(Truncate(u"abe\u0301x", 8) == u"abe\u0301");

    // Surrogate pair
    CHECK(Truncate(u"a\U0001F35Db", 4) == u"a");
    CHECK(Truncate(u"a\U0001F35Db", 6) == u"a\U0001F35D");

    // Flags consist of two surrogate pairs. Where one ends depends on the number of the preceding ones.
    constexpr auto flags = u"\U0001F1ED\U0001F1FA\U0001F1ED\U0001F1FA"sv;
    CHECK(Truncate(flags, 4) == u"");
    CHECK(Truncate(flags, 8) == flags.substr(0, 4));
    CHECK(Truncate(flags, 12) == flags.substr(0, 4));
    CHECK(Truncate(flags, 14) == flags.substr(0, 4));

    // Family emoji: joined from several characters
    constexpr auto family = u"x\U0001F468\u200D\U0001F469\u200D\U0001F467y"sv;
    for (std::size_t length = 1; length < 9; ++length)
        CHECK(Truncate(family, 2 * length) == u"x");
    CHECK(Truncate(family, 18) == family.substr(0, 9));
}

TEST_CASE("GraphemeTruncator returns nothing if the first grapheme is too long", "[Unicode]")
{
    std::u16string text{u"a"};
    text.append(1000, u'\u0301');
    CHECK(Truncate(text, 512) == u"");
    CHECK(Truncate(text + u"b", 2002) == text);
}

TEST_CASE("GraphemeTruncator can be reused", "[Unicode]")
{
    tagl::GraphemeTruncator truncator;
    CHECK(truncator.Truncate(std::u16string(100'000, u'x'), 50'000).size() == 25'000);
    CHECK(truncator.Truncate(u"e\u0301e\u0301", 6) == u"e\u0301");
    CHECK(truncator.Truncate(u"abc", 4) == u"ab");
}
