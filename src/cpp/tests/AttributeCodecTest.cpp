#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "AttributeCodec.hpp"

namespace tagl::codec_test
{

    // The limits are in bytes, so 8 bytes are 4 UTF-16 code units
    DEFINE_TEXT_PART(KeptText,      8u, 16u, Keep);
    DEFINE_TEXT_PART(TruncatedText, 8u, 16u, Truncate);
    DEFINE_DYNAMIC_ENUM_PART(KeptEnum,      8u, 16u, Keep);
    DEFINE_DYNAMIC_ENUM_PART(TruncatedEnum, 8u, 16u, Truncate);
    DEFINE_STATIC_ENUM_PART(StaticEnum, ("z", "\xC3\xA1rv\xC3\xADz", "a"));

} // namespace tagl::codec_test

namespace
{

    using namespace tagl::codec_test;
    using tagl::Codec;

    // Encodes and merges a single word
    template<class T>
    auto Encode(Codec<T>& codec, const std::string_view text)
    {
        auto expander = codec.GetExpander();
        const auto encoded = expander.Encode(text);
        codec.Merge(std::move(expander));
        return encoded;
    }

} // namespace

TEST_CASE("Text codec stores long texts according to the strategy", "[AttributeCodec]")
{
    Codec<KeptText>      kept;
    Codec<TruncatedText> truncated;

    const auto check = [&](const std::string_view text, const std::u16string_view expected, const std::u16string_view expectedTruncated)
    {
        CHECK(kept.Decode(kept.Encode(text)) == expected);
        CHECK(truncated.Decode(truncated.Encode(text)) == expectedTruncated);
    };
    check("", u"", u"");
    check("abcd", u"abcd", u"abcd");
    check("abcde", u"abcde", u"abcd");
    check("longer than a page", u"longer than a page", u"long");
    check("\xC3\xA1rv\xC3\xADz", u"\u00E1rv\u00EDz", u"\u00E1rv\u00ED");
    check("abce\xCC\x81", u"abce\u0301", u"abc");
}

TEST_CASE("Text codec never moves the stored texts", "[AttributeCodec]")
{
    Codec<KeptText> codec;
    std::vector<tagl_utf16_string_view> encoded;
    std::vector<std::u16string>  expected;
    for (int i = 0; i < 2000; ++i)
    {
        // Both below and above the limit
        const auto text = std::to_string(i * 37);
        encoded.push_back(codec.Encode(text));
        expected.emplace_back(text.begin(), text.end());
    }
    for (std::size_t i = 0; i < encoded.size(); ++i)
        REQUIRE(codec.Decode(encoded[i]) == expected[i]);
}

TEST_CASE("Text codec does not refer to the encoded text", "[AttributeCodec]")
{
    Codec<KeptText> codec;
    CHECK(codec.Encode("").str == nullptr);
}

TEST_CASE("Static enum codec decodes to UTF-16", "[AttributeCodec]")
{
    Codec<StaticEnum> codec;
    for (const auto& [utf8, utf16] : {std::pair{"a", u"a"}, {"z", u"z"}, {"\xC3\xA1rv\xC3\xADz", u"\u00E1rv\u00EDz"}})
        CHECK(codec.Decode(codec.Encode(utf8)) == utf16);

    CHECK(codec.Decode(codec.Encode("b")) == u"!INVALID ENUM!");
    CHECK(codec.Decode(static_cast<std::uint64_t>(-1)) == u"!INVALID ENUM!");
}

TEST_CASE("Dynamic enum codec decodes merged words", "[AttributeCodec]")
{
    Codec<KeptEnum> codec;
    CHECK(codec.Decode(0) == u"");
    CHECK(codec.Decode(1) == u"!OUT OF RANGE!");

    auto expander = codec.GetExpander();
    const auto first  = expander.Encode("\xC3\xA1");
    const auto second = expander.Encode("longer than a page");
    CHECK(expander.Encode("") == 0);
    CHECK(expander.Encode("\xC3\xA1") == first);
    CHECK(first != second);
    CHECK(codec.Decode(first) == u"!OUT OF RANGE!");
    codec.Merge(std::move(expander));

    const auto firstView = codec.Decode(first);
    CHECK(firstView == u"\u00E1");
    CHECK(codec.Decode(second) == u"longer than a page");

    // Known words keep their code, new ones do not disturb the others
    auto next = codec.GetExpander();
    CHECK(next.Encode("longer than a page") == second);
    std::vector<std::uint64_t> encoded;
    for (int i = 0; i < 1000; ++i)
        encoded.push_back(next.Encode(std::format("w{}", i)));
    codec.Merge(std::move(next));

    CHECK(codec.Decode(first).data() == firstView.data());
    CHECK(firstView == u"\u00E1");
    for (int i = 0; i < 1000; ++i)
    {
        const auto expected = std::format("w{}", i);
        REQUIRE(codec.Decode(encoded[i]) == std::u16string(expected.begin(), expected.end()));
    }
}

TEST_CASE("Dynamic enum codec forgets the words of an abandoned expander", "[AttributeCodec]")
{
    Codec<KeptEnum> codec;
    {
        auto expander = codec.GetExpander();
        (void)expander.Encode("lost");
    }
    const auto encoded = Encode(codec, "found");
    CHECK(codec.Decode(encoded) == u"found");
    CHECK(codec.Decode(encoded + 1) == u"!OUT OF RANGE!");
}

TEST_CASE("Dynamic enum codec truncates words before encoding them", "[AttributeCodec]")
{
    Codec<TruncatedEnum> codec;
    const auto encoded = Encode(codec, "abcd");
    CHECK(Encode(codec, "abcde") == encoded);
    CHECK(Encode(codec, "abcd\xCC\x81") != encoded); // The accent belongs to the last character
    CHECK(codec.Decode(Encode(codec, "abcd\xCC\x81")) == u"abc");

    // More bytes than the limit in UTF-8, but not in UTF-16
    CHECK(codec.Decode(Encode(codec, "\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC")) == u"\u20AC\u20AC\u20AC\u20AC");

    // Not even the first character fits
    CHECK(Encode(codec, "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7") == 0);
}
