#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <meta>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

#include "Utils.hpp"

using namespace tagl::_detail;
using namespace std::string_view_literals;

namespace
{

    // Distinct names for the same type
    using IntAlias = int;

    template<class T>
    using Identity = T;

    enum class LookupError
    {
        None,
        NotInPack,
        NotUnique,
        Unknown
    };

    consteval LookupError ClassifyError(const std::meta::exception& e)
    {
        const std::string_view message = e.what();
        if (message.contains("not in pack"))
            return LookupError::NotInPack;
        if (message.contains("not unique in pack"))
            return LookupError::NotUnique;
        return LookupError::Unknown;
    }

    template<class T, class...Pack>
    consteval LookupError IndexOfError()
    {
        try
        {
            static_cast<void>(IndexOf<T>(TypePack<Pack...>{}));
            return LookupError::None;
        }
        catch (const std::meta::exception& e)
        {
            return ClassifyError(e);
        }
    }

    template<class T, class...Pack>
    consteval LookupError UniqueInError()
    {
        try
        {
            static_cast<void>(UniqueIn<T>(TypePack<Pack...>{}));
            return LookupError::None;
        }
        catch (const std::meta::exception& e)
        {
            return ClassifyError(e);
        }
    }

} // namespace

TEST_CASE("IsPowerOfTwo", "[Utils]")
{
    constexpr auto maxValue = std::numeric_limits<std::size_t>::max();
    constexpr auto highBit  = maxValue / 2 + 1;

    STATIC_REQUIRE(IsPowerOfTwo(1));
    STATIC_REQUIRE(IsPowerOfTwo(2));
    STATIC_REQUIRE(IsPowerOfTwo(4));
    STATIC_REQUIRE(IsPowerOfTwo(4096));
    STATIC_REQUIRE(IsPowerOfTwo(highBit));

    STATIC_REQUIRE_FALSE(IsPowerOfTwo(0));
    STATIC_REQUIRE_FALSE(IsPowerOfTwo(3));
    STATIC_REQUIRE_FALSE(IsPowerOfTwo(6));
    STATIC_REQUIRE_FALSE(IsPowerOfTwo(4095));
    STATIC_REQUIRE_FALSE(IsPowerOfTwo(4097));
    STATIC_REQUIRE_FALSE(IsPowerOfTwo(highBit + 1));
    STATIC_REQUIRE_FALSE(IsPowerOfTwo(maxValue));
}

TEST_CASE("ValidIndexZB", "[Utils]")
{
    SECTION("Accepts indices within the container only")
    {
        const std::vector<int> items(3);
        REQUIRE(ValidIndexZB(0, items));
        REQUIRE(ValidIndexZB(2, items));
        REQUIRE_FALSE(ValidIndexZB(3, items));
        REQUIRE_FALSE(ValidIndexZB(100, items));
    }

    SECTION("Rejects every index of an empty container")
    {
        const std::vector<int> empty;
        REQUIRE_FALSE(ValidIndexZB(0, empty));
        REQUIRE_FALSE(ValidIndexZB(0u, empty));
        REQUIRE_FALSE(ValidIndexZB(-1, empty));
    }

    SECTION("Rejects negative indices of any width")
    {
        const std::vector<int> items(300);
        REQUIRE_FALSE(ValidIndexZB(-1, items));
        REQUIRE_FALSE(ValidIndexZB(std::int8_t{-1}, items));
        REQUIRE_FALSE(ValidIndexZB(std::numeric_limits<std::int64_t>::min(), items));
    }

    SECTION("Handles unsigned and wide indices")
    {
        const std::vector<int> items(300);
        REQUIRE(ValidIndexZB(std::uint8_t{255}, items));
        REQUIRE(ValidIndexZB(std::size_t{299}, items));
        REQUIRE_FALSE(ValidIndexZB(std::size_t{300}, items));
        REQUIRE_FALSE(ValidIndexZB(std::numeric_limits<std::size_t>::max(), items));

        // Would be valid if truncated to 32 bits
        REQUIRE_FALSE(ValidIndexZB(std::uint64_t{1} << 32, items));
    }

    SECTION("Works with other random-access containers")
    {
        const std::deque<int> deque(2);
        REQUIRE(ValidIndexZB(1, deque));
        REQUIRE_FALSE(ValidIndexZB(2, deque));

        const std::span<const int> span;
        REQUIRE_FALSE(ValidIndexZB(0, span));
    }

    SECTION("Can be evaluated at compile time")
    {
        STATIC_REQUIRE(ValidIndexZB(2, "abc"sv));
        STATIC_REQUIRE_FALSE(ValidIndexZB(3, "abc"sv));
        STATIC_REQUIRE_FALSE(ValidIndexZB(-1, std::array{1, 2, 3}));
    }
}

TEST_CASE("UniqueIn", "[Utils]")
{
    STATIC_REQUIRE(UniqueIn<int>(TypePack<int>{}));
    STATIC_REQUIRE(UniqueIn<char>(TypePack<int, char, float>{}));
    STATIC_REQUIRE_FALSE(UniqueIn<int>(TypePack<int, char, int>{}));

    // Only the requested type has to be unique
    STATIC_REQUIRE(UniqueIn<char>(TypePack<int, char, int>{}));

    // Aliases are the same type, cv-qualified types and references are not
    STATIC_REQUIRE(UniqueIn<IntAlias>(TypePack<int, char>{}));
    STATIC_REQUIRE_FALSE(UniqueIn<int>(TypePack<int, IntAlias>{}));
    STATIC_REQUIRE_FALSE(UniqueIn<int>(TypePack<int, Identity<int>>{}));
    STATIC_REQUIRE(UniqueIn<int>(TypePack<int, const int, int&>{}));

    STATIC_REQUIRE(UniqueInError<int, int, int>() == LookupError::None);
    STATIC_REQUIRE(UniqueInError<int, char, float>() == LookupError::NotInPack);
    STATIC_REQUIRE(UniqueInError<int, const int, int&>() == LookupError::NotInPack);
}

TEST_CASE("UniqueTypes", "[Utils]")
{
    STATIC_REQUIRE(UniqueTypes<int>());
    STATIC_REQUIRE(UniqueTypes<int, char, float>());
    STATIC_REQUIRE_FALSE(UniqueTypes<int, int>());
    STATIC_REQUIRE_FALSE(UniqueTypes<int, char, int>());
    STATIC_REQUIRE_FALSE(UniqueTypes<char, int, int>());

    // Aliases are the same type, cv-qualified types and references are not
    STATIC_REQUIRE_FALSE(UniqueTypes<int, IntAlias>());
    STATIC_REQUIRE_FALSE(UniqueTypes<int, Identity<int>>());
    STATIC_REQUIRE(UniqueTypes<int, const int, int&, int*>());

    // The pack can be deduced from an argument
    STATIC_REQUIRE(UniqueTypes(TypePack<int, char>{}));
    STATIC_REQUIRE_FALSE(UniqueTypes(TypePack<int, int>{}));
}

TEST_CASE("IndexOf", "[Utils]")
{
    STATIC_REQUIRE(IndexOf<int>(TypePack<int>{}) == 0);
    STATIC_REQUIRE(IndexOf<int>(TypePack<int, char, float>{}) == 0);
    STATIC_REQUIRE(IndexOf<char>(TypePack<int, char, float>{}) == 1);
    STATIC_REQUIRE(IndexOf<float>(TypePack<int, char, float>{}) == 2);

    // Only the requested type has to be unique
    STATIC_REQUIRE(IndexOf<char>(TypePack<int, int, char>{}) == 2);

    // Aliases are the same type, cv-qualified types and references are not
    STATIC_REQUIRE(IndexOf<IntAlias>(TypePack<char, int>{}) == 1);
    STATIC_REQUIRE(IndexOf<int>(TypePack<char, Identity<int>>{}) == 1);
    STATIC_REQUIRE(IndexOf<int>(TypePack<const int, int&, int>{}) == 2);

    STATIC_REQUIRE(IndexOfError<int, char, int>() == LookupError::None);
    STATIC_REQUIRE(IndexOfError<int, char, float>() == LookupError::NotInPack);
    STATIC_REQUIRE(IndexOfError<int, int, int>() == LookupError::NotUnique);
    STATIC_REQUIRE(IndexOfError<int, char, int, float, IntAlias>() == LookupError::NotUnique);
}

TEST_CASE("AreUnique", "[Utils]")
{
    STATIC_REQUIRE(AreUnique(std::array<std::string_view, 0>{}));
    STATIC_REQUIRE(AreUnique(std::array{"a"sv}));
    STATIC_REQUIRE(AreUnique(std::array{"b"sv, "a"sv, "c"sv}));
    STATIC_REQUIRE(AreUnique(std::array{"a"sv, "A"sv, "aa"sv, ""sv}));

    STATIC_REQUIRE_FALSE(AreUnique(std::array{"a"sv, "a"sv}));
    STATIC_REQUIRE_FALSE(AreUnique(std::array{"a"sv, "b"sv, "a"sv}));
    STATIC_REQUIRE_FALSE(AreUnique(std::array{""sv, "a"sv, ""sv}));
}

TEST_CASE("SortStrings", "[Utils]")
{
    STATIC_REQUIRE(SortStrings().empty());
    STATIC_REQUIRE(SortStrings("a") == std::array{"a"sv});
    STATIC_REQUIRE(SortStrings("b", "c", "a") == std::array{"a"sv, "b"sv, "c"sv});

    // Lexicographic and case-sensitive order
    STATIC_REQUIRE(SortStrings("b", "ab", "B", "a", "") == std::array{""sv, "B"sv, "a"sv, "ab"sv, "b"sv});

    // Duplicates are preserved, so that AreUnique can detect them
    STATIC_REQUIRE(SortStrings("b", "a", "b") == std::array{"a"sv, "b"sv, "b"sv});
    STATIC_REQUIRE_FALSE(AreUnique(SortStrings("b", "a", "b")));

    // String literals and string views can be mixed
    STATIC_REQUIRE(SortStrings("b", "a"sv) == std::array{"a"sv, "b"sv});
    STATIC_REQUIRE(std::is_same_v<decltype(SortStrings("b", "a"sv)), std::array<std::string_view, 2>>);
}
