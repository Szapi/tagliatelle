#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "StableTextBuffer.hpp"
#include "WordDictionary.hpp"

using namespace std::string_view_literals;

namespace
{

    using tagl::WordDictionary;
    using tagl::_detail::Constant;
    using tagl::_detail::With;

    using Buffer     = tagl::StableTextBuffer<64>;
    using Dictionary = WordDictionary<unsigned int, Buffer::StorageInterface>;

    static_assert(!std::is_copy_constructible_v<Dictionary>);
    static_assert(!std::is_copy_assignable_v<Dictionary>);
    static_assert(std::is_move_constructible_v<Dictionary>);
    static_assert(std::is_move_assignable_v<Dictionary>);

    static_assert(!std::is_copy_constructible_v<Dictionary::Expander>);
    static_assert(!std::is_copy_assignable_v<Dictionary::Expander>);
    static_assert(std::is_move_constructible_v<Dictionary::Expander>);
    static_assert(std::is_move_assignable_v<Dictionary::Expander>);

    constexpr auto OutOfRange     = "!OUT OF RANGE!"sv;
    constexpr auto DictionaryFull = "!DICTIONARY FULL!"sv;

    // Counts the stored strings
    class CountingStorage
    {
    public:
        CountingStorage(Buffer& buf, int& counterIn) : storage{buf.GetInterface()}, counter{&counterIn} {}

        [[nodiscard]] std::string_view Store(const std::string_view str)
        {
            ++*counter;
            return storage.Store(str);
        }

    private:
        Buffer::StorageInterface storage;
        int*                     counter;
    };

    // Runs out of memory on request
    class FailingStorage
    {
    public:
        FailingStorage(Buffer& buf, const bool& failIn) : storage{buf.GetInterface()}, fail{&failIn} {}

        [[nodiscard]] std::string_view Store(const std::string_view str)
        {
            if (*fail)
                throw std::bad_alloc{};
            return storage.Store(str);
        }

    private:
        Buffer::StorageInterface storage;
        const bool*              fail;
    };

    std::string NthWord(const int n)
    {
        return "word" + std::to_string(n);
    }

} // namespace

TEST_CASE("WordDictionary contains only the empty string by default", "[WordDictionary]")
{
    Buffer buf;
    Dictionary dict{buf.GetInterface()};

    REQUIRE(dict.Encode("") == 0u);
    REQUIRE(dict.Encode(std::string_view{}) == 0u);
    REQUIRE(dict.TryEncode("") == 0u);
    REQUIRE(dict.Decode(0u) == "");

    REQUIRE(dict.TryEncode("a") == std::nullopt);
    REQUIRE(dict.Decode(1u) == OutOfRange);
}

TEST_CASE("WordDictionary::Encode assigns consecutive values to new words", "[WordDictionary]")
{
    Buffer buf;
    Dictionary dict{buf.GetInterface()};

    SECTION("Known words keep their values")
    {
        REQUIRE(dict.Encode("a") == 1u);
        REQUIRE(dict.Encode("a") == 1u);
        REQUIRE(dict.Encode("b") == 2u);
        REQUIRE(dict.Encode("a") == 1u);
        REQUIRE(dict.Encode("") == 0u);
        REQUIRE(dict.Encode("abc") == 3u);
    }

    SECTION("Similar words are different")
    {
        REQUIRE(dict.Encode("a") == 1u);
        REQUIRE(dict.Encode("A") == 2u);
        REQUIRE(dict.Encode("aa") == 3u);
        REQUIRE(dict.Encode("a ") == 4u);
        REQUIRE(dict.Encode("a\0"sv) == 5u);
        REQUIRE(dict.Decode(1u) == "a");
        REQUIRE(dict.Decode(5u) == "a\0"sv);
    }

    SECTION("Words are independent of the source")
    {
        std::string source = "abc";
        REQUIRE(dict.Encode(source) == 1u);

        source = "xyz";
        REQUIRE(dict.Decode(1u) == "abc");
        REQUIRE(dict.Encode("abc") == 1u);
        REQUIRE(dict.Encode(source) == 2u);
    }
}

TEST_CASE("WordDictionary::TryEncode finds known words only", "[WordDictionary]")
{
    Buffer buf;
    Dictionary dict{buf.GetInterface()};
    REQUIRE(dict.Encode("a") == 1u);

    REQUIRE(dict.TryEncode("a") == 1u);
    REQUIRE(dict.TryEncode("b") == std::nullopt);

    // The unknown word was not added
    REQUIRE(dict.TryEncode("b") == std::nullopt);
    REQUIRE(dict.Decode(2u) == OutOfRange);
    REQUIRE(dict.Encode("c") == 2u);
}

TEST_CASE("WordDictionary stores every word once", "[WordDictionary]")
{
    Buffer buf;
    int storeCount = 0;

    // Has space for three words
    WordDictionary dict{With<unsigned int>{}, CountingStorage{buf, storeCount}, Constant<unsigned int, 4>{}};

    dict.Encode("");
    dict.TryEncode("a");
    REQUIRE(storeCount == 0);

    dict.Encode("a");
    dict.Encode("a");
    dict.TryEncode("a");
    REQUIRE(storeCount == 1);

    auto expander = dict.GetExpander();
    expander.Encode("");
    expander.Encode("a");
    REQUIRE(storeCount == 1);

    expander.Encode("b");
    expander.Encode("b");
    REQUIRE(storeCount == 2);

    REQUIRE(dict.Merge(std::move(expander)));
    dict.Encode("b");
    REQUIRE(storeCount == 2);

    // Words that do not fit are not stored
    dict.Encode("c");
    REQUIRE(storeCount == 3);
    dict.Encode("d");
    dict.GetExpander().Encode("d");
    REQUIRE(storeCount == 3);
}

TEST_CASE("WordDictionary never invalidates decoded words when growing", "[WordDictionary]")
{
    constexpr int wordCount = 1000;

    Buffer buf;
    Dictionary dict{buf.GetInterface()};

    std::vector<std::string_view> views;

    SECTION("Growing by Encode")
    {
        for (int i = 1; i <= wordCount; ++i)
        {
            REQUIRE(dict.Encode(NthWord(i)) == static_cast<unsigned int>(i));
            views.push_back(dict.Decode(i));
        }
    }

    SECTION("Growing by Merge")
    {
        for (int i = 1; i <= wordCount;)
        {
            const int first    = i;
            auto      expander = dict.GetExpander();
            for (; i < first + 100; ++i)
                REQUIRE(expander.Encode(NthWord(i)) == static_cast<unsigned int>(i));

            REQUIRE(dict.Merge(std::move(expander)));
            for (int j = first; j < i; ++j)
                views.push_back(dict.Decode(j));
        }
    }

    REQUIRE(views.size() == wordCount);
    for (int i = 1; i <= wordCount; ++i)
    {
        const auto view = views[i - 1];
        REQUIRE(view == NthWord(i));
        REQUIRE(dict.Decode(i).data() == view.data());
        REQUIRE(dict.Encode(view) == static_cast<unsigned int>(i));
    }
    REQUIRE(dict.Decode(wordCount + 1) == OutOfRange);
}

TEST_CASE("WordDictionary reserves the maximum value for words that do not fit", "[WordDictionary]")
{
    // Has space for two words
    Buffer buf;
    WordDictionary dict{With<unsigned int>{}, buf.GetInterface(), Constant<unsigned int, 3>{}};
    REQUIRE(dict.Encode("a") == 1u);
    REQUIRE(dict.Decode(3u) == OutOfRange);

    SECTION("Filled by Encode")
    {
        REQUIRE(dict.Encode("b") == 2u);
    }

    SECTION("Filled by Merge")
    {
        auto expander = dict.GetExpander();
        REQUIRE(expander.Encode("b") == 2u);
        REQUIRE(expander.Encode("c") == 3u);

        // Known words can still be encoded by a full expander
        REQUIRE(expander.Encode("") == 0u);
        REQUIRE(expander.Encode("a") == 1u);
        REQUIRE(expander.Encode("b") == 2u);
        REQUIRE(dict.Merge(std::move(expander)));
    }

    REQUIRE(dict.Encode("c") == 3u);
    REQUIRE(dict.Encode("d") == 3u);
    REQUIRE(dict.TryEncode("c") == std::nullopt);

    REQUIRE(dict.Encode("") == 0u);
    REQUIRE(dict.Encode("a") == 1u);
    REQUIRE(dict.Encode("b") == 2u);

    REQUIRE(dict.Decode(1u) == "a");
    REQUIRE(dict.Decode(2u) == "b");
    REQUIRE(dict.Decode(3u) == DictionaryFull);
    REQUIRE(dict.Decode(4u) == OutOfRange);

    // Expanders cannot add anything to a full dictionary
    auto expander = dict.GetExpander();
    REQUIRE(expander.Encode("b") == 2u);
    REQUIRE(expander.Encode("c") == 3u);
    REQUIRE_FALSE(dict.Merge(std::move(expander)));
    REQUIRE(dict.Decode(3u) == DictionaryFull);
    REQUIRE(dict.Decode(4u) == OutOfRange);
}

TEMPLATE_TEST_CASE("WordDictionary can use the whole range of the encoded type", "[WordDictionary]",
    std::uint8_t, std::int8_t)
{
    constexpr int maxValue = std::numeric_limits<TestType>::max();

    Buffer buf;
    WordDictionary<TestType, Buffer::StorageInterface> dict{buf.GetInterface()};

    // Casts to int make the values readable in the test output
    const auto fill = [&](auto& encoder)
    {
        for (int i = 1; i < maxValue; ++i)
            REQUIRE(static_cast<int>(encoder.Encode(NthWord(i))) == i);
        REQUIRE(static_cast<int>(encoder.Encode("too many")) == maxValue);
    };

    SECTION("Filled by Encode")
    {
        fill(dict);
    }

    SECTION("Filled by Merge")
    {
        auto expander = dict.GetExpander();
        fill(expander);
        REQUIRE(dict.Merge(std::move(expander)));
    }

    for (int i = 1; i < maxValue; ++i)
        REQUIRE(dict.Decode(static_cast<TestType>(i)) == NthWord(i));

    REQUIRE(dict.Decode(static_cast<TestType>(maxValue)) == DictionaryFull);
    REQUIRE(static_cast<int>(dict.Encode("too many")) == maxValue);

    if constexpr (std::is_signed_v<TestType>)
        REQUIRE(dict.Decode(TestType{-1}) == OutOfRange);
}

TEST_CASE("WordDictionary::Expander collects new words separately", "[WordDictionary]")
{
    Buffer buf;
    Dictionary dict{buf.GetInterface()};
    REQUIRE(dict.Encode("a") == 1u);
    REQUIRE(dict.Encode("b") == 2u);

    auto expander = dict.GetExpander();

    SECTION("Words of the dictionary keep their values")
    {
        REQUIRE(expander.Encode("") == 0u);
        REQUIRE(expander.Encode("b") == 2u);
        REQUIRE(expander.Encode("a") == 1u);
    }

    SECTION("New words continue the values of the dictionary")
    {
        REQUIRE(expander.Encode("c") == 3u);
        REQUIRE(expander.Encode("d") == 4u);
        REQUIRE(expander.Encode("c") == 3u);
    }

    SECTION("New words are independent of the source")
    {
        std::string source = "abc";
        REQUIRE(expander.Encode(source) == 3u);

        source = "xyz";
        REQUIRE(expander.Encode("abc") == 3u);
        REQUIRE(expander.Encode(source) == 4u);

        source = "123";
        REQUIRE(dict.Merge(std::move(expander)));
        REQUIRE(dict.Decode(3u) == "abc");
        REQUIRE(dict.Decode(4u) == "xyz");
    }

    SECTION("The dictionary does not change without merging")
    {
        REQUIRE(expander.Encode("c") == 3u);
        REQUIRE(dict.TryEncode("c") == std::nullopt);
        REQUIRE(dict.Decode(3u) == OutOfRange);

        // The value is still available
        REQUIRE(dict.Encode("d") == 3u);
        REQUIRE(dict.Decode(3u) == "d");
    }

    SECTION("New words are kept when moved")
    {
        REQUIRE(expander.Encode("c") == 3u);

        auto target = std::move(expander);
        REQUIRE(target.Encode("c") == 3u);
        REQUIRE(target.Encode("d") == 4u);
        REQUIRE(dict.Merge(std::move(target)));
        REQUIRE(dict.Decode(3u) == "c");
        REQUIRE(dict.Decode(4u) == "d");
    }
}

TEST_CASE("WordDictionary::Merge adds the words of an expander", "[WordDictionary]")
{
    Buffer buf;
    Dictionary dict{buf.GetInterface()};

    SECTION("Into an empty dictionary")
    {
        auto expander = dict.GetExpander();
        REQUIRE(expander.Encode("a") == 1u);
        REQUIRE(dict.Merge(std::move(expander)));
        REQUIRE(dict.TryEncode("a") == 1u);
        REQUIRE(dict.Decode(0u) == "");
        REQUIRE(dict.Decode(1u) == "a");
    }

    SECTION("Into a dictionary with words")
    {
        REQUIRE(dict.Encode("a") == 1u);
        REQUIRE(dict.Encode("b") == 2u);

        auto expander = dict.GetExpander();
        REQUIRE(expander.Encode("c") == 3u);
        REQUIRE(expander.Encode("a") == 1u);
        REQUIRE(expander.Encode("d") == 4u);
        REQUIRE(dict.Merge(std::move(expander)));

        REQUIRE(dict.TryEncode("a") == 1u);
        REQUIRE(dict.TryEncode("b") == 2u);
        REQUIRE(dict.TryEncode("c") == 3u);
        REQUIRE(dict.TryEncode("d") == 4u);

        REQUIRE(dict.Decode(1u) == "a");
        REQUIRE(dict.Decode(2u) == "b");
        REQUIRE(dict.Decode(3u) == "c");
        REQUIRE(dict.Decode(4u) == "d");
        REQUIRE(dict.Decode(5u) == OutOfRange);

        // The dictionary can grow further
        REQUIRE(dict.Encode("e") == 5u);
        REQUIRE(dict.Decode(5u) == "e");
        REQUIRE(dict.GetExpander().Encode("f") == 6u);
    }

    SECTION("Nothing changes without new words")
    {
        REQUIRE(dict.Encode("a") == 1u);

        auto expander = dict.GetExpander();
        REQUIRE(expander.Encode("") == 0u);
        REQUIRE(expander.Encode("a") == 1u);
        REQUIRE_FALSE(dict.Merge(std::move(expander)));

        REQUIRE(dict.Decode(1u) == "a");
        REQUIRE(dict.Decode(2u) == OutOfRange);
        REQUIRE(dict.Encode("b") == 2u);
    }
}

#ifdef ENABLE_DEBUG_MACROS

// Expanders are not checked without the debug macros
TEST_CASE("WordDictionary::Merge rejects invalid expanders", "[WordDictionary]")
{
    Buffer buf;
    Dictionary dict{buf.GetInterface()};
    REQUIRE(dict.Encode("a") == 1u);

    SECTION("Expander of another dictionary")
    {
        Dictionary other{buf.GetInterface()};
        REQUIRE(other.Encode("a") == 1u);

        auto expander = other.GetExpander();
        REQUIRE(expander.Encode("x") == 2u);
        REQUIRE_THROWS_AS(dict.Merge(std::move(expander)), std::runtime_error);
    }

    SECTION("Expander created before the last change of the dictionary")
    {
        auto expander = dict.GetExpander();
        REQUIRE(expander.Encode("x") == 2u);

        auto other = dict.GetExpander();
        REQUIRE(other.Encode("b") == 2u);
        REQUIRE(dict.Merge(std::move(other)));
        REQUIRE_THROWS_AS(dict.Merge(std::move(expander)), std::runtime_error);
    }

    // The dictionary did not change
    REQUIRE(dict.TryEncode("x") == std::nullopt);
    REQUIRE(dict.Decode(1u) == "a");
    REQUIRE(dict.Encode("b") == 2u);
    REQUIRE(dict.Decode(2u) == "b");
}

#endif

TEST_CASE("WordDictionary stays consistent when a word cannot be stored", "[WordDictionary]")
{
    Buffer buf;
    bool fail = false;

    // Has space for three words
    WordDictionary dict{With<unsigned int>{}, FailingStorage{buf, fail}, Constant<unsigned int, 4>{}};
    REQUIRE(dict.Encode("a") == 1u);

    const auto checkEncoder = [&](auto& encoder)
    {
        fail = true;
        REQUIRE_THROWS_AS(encoder.Encode("b"), std::bad_alloc);
        REQUIRE_THROWS_AS(encoder.Encode("b"), std::bad_alloc); // Still unknown
        REQUIRE(encoder.Encode("a") == 1u);
        REQUIRE(dict.TryEncode("b") == std::nullopt);
        REQUIRE(dict.Decode(2u) == OutOfRange);

        // The value of the failed word is still available
        fail = false;
        REQUIRE(encoder.Encode("c") == 2u);

        // The last free value
        fail = true;
        REQUIRE_THROWS_AS(encoder.Encode("b"), std::bad_alloc);
        fail = false;
        REQUIRE(encoder.Encode("b") == 3u);
        REQUIRE(encoder.Encode("c") == 2u);

        // Words that do not fit are not stored, so they cannot fail
        fail = true;
        REQUIRE(encoder.Encode("d") == 4u);
    };

    SECTION("Encode")
    {
        checkEncoder(dict);
    }

    SECTION("Expander::Encode")
    {
        auto expander = dict.GetExpander();
        checkEncoder(expander);
        REQUIRE(dict.Merge(std::move(expander)));
    }

    REQUIRE(dict.Decode(1u) == "a");
    REQUIRE(dict.Decode(2u) == "c");
    REQUIRE(dict.Decode(3u) == "b");
    REQUIRE(dict.Decode(4u) == DictionaryFull);
}

#ifdef ENABLE_DEBUG_MACROS

// Stores only the first 4 characters
class TruncatingStorage
{
public:
    TruncatingStorage(Buffer& buf) : buf{&buf} {}
    std::string_view Store(const std::string_view str) { return buf->Store(str.substr(0, 4)); }

private:
    Buffer* buf;
};

// The stored text is not checked without the debug macros
TEST_CASE("WordDictionary::Encode rejects words changed by the storage", "[WordDictionary]")
{
    Buffer buf;
    WordDictionary<unsigned int, TruncatingStorage> dict{TruncatingStorage{buf}};

    REQUIRE_THROWS_AS(dict.Encode("abcdef"), std::runtime_error);

    // The dictionary did not change
    REQUIRE(dict.TryEncode("abcdef") == std::nullopt);
    REQUIRE(dict.TryEncode("abcd") == std::nullopt);
    REQUIRE(dict.Decode(1u) == OutOfRange);
    REQUIRE(dict.Encode("xyz") == 1u);
    REQUIRE(dict.Decode(1u) == "xyz");
}

#endif

TEST_CASE("WordDictionary can be moved", "[WordDictionary]")
{
    Buffer buf;
    Dictionary source{buf.GetInterface()};
    REQUIRE(source.Encode("a") == 1u);
    REQUIRE(source.Encode("b") == 2u);
    const auto view = source.Decode(2u);

    const auto checkTarget = [&](Dictionary& target)
    {
        REQUIRE(target.TryEncode("a") == 1u);
        REQUIRE(target.TryEncode("b") == 2u);
        REQUIRE(target.TryEncode("x") == std::nullopt);
        REQUIRE(target.Decode(1u) == "a");
        REQUIRE(target.Decode(2u).data() == view.data());
        REQUIRE(target.Decode(3u) == OutOfRange);

        REQUIRE(target.Encode("c") == 3u);
        REQUIRE(target.Decode(3u) == "c");
    };

    SECTION("Move construction")
    {
        Dictionary target{std::move(source)};
        checkTarget(target);
    }

    SECTION("Move assignment replaces existing words")
    {
        Buffer otherBuf;
        Dictionary target{otherBuf.GetInterface()};
        for (const auto word : {"x", "y", "z", "a"})
            target.Encode(word);

        target = std::move(source);
        checkTarget(target);
    }
}
