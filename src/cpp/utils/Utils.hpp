#pragma once

#include <algorithm>
#include <array>
#include <iterator>
#include <meta>
#include <ranges>
#include <source_location>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "ClassUtils.hpp"
#include "DebugMacros.hpp"
    
namespace tagl::_detail
{

// ----------------------------------------------------------------
// Template metaprogramming utilities

    template<class> struct With{};

    template<class T, T> struct Constant {};

// ----------------------------------------------------------------
// Mathematical utilities

    [[nodiscard]] consteval bool IsPowerOfTwo(const std::size_t n)
    {
        return n != 0u && !(n & (n - 1u));
    }

    // Valid zero-based index for random-access container
    template<class Int, class Cont>
    [[nodiscard]] constexpr bool ValidIndexZB(const Int idx, const Cont& container)
    {
        static_assert(std::ranges::random_access_range<Cont>);
        return idx >= 0 && static_cast<std::size_t>(idx) < container.size();
    }

// ----------------------------------------------------------------
// Parameter pack traits

    template<class...>
    struct TypePack {};

    template<class T, class...Pack>
    consteval bool UniqueIn(TypePack<Pack...> pack, std::source_location sl = std::source_location::current())
    {
        static_assert(sizeof...(Pack) != 0);
        using namespace std::string_literals;
        using std::meta::dealias;

        const auto n = std::ranges::count(std::array{dealias(^^Pack)...}, dealias(^^T));
        if (n == 0)
            throw std::meta::exception("Type '"s + std::meta::display_string_of(^^T) + "' not in pack", ^^pack, sl);
        return n == 1;
    }

    template<class...Pack>
    consteval bool UniqueTypes(TypePack<Pack...> = {})
    {
        static_assert(sizeof...(Pack) != 0);
        using std::meta::dealias;
        return ((std::ranges::count(std::array{dealias(^^Pack)...}, dealias(^^Pack)) == 1u) && ...);
    }    

    // Zero-based index of a type in a pack
    template<class T, class...Pack>
    consteval std::size_t IndexOf(TypePack<Pack...> pack, std::source_location sl = std::source_location::current())
    {
        static_assert(sizeof...(Pack) != 0);
        using namespace std::string_literals;
        namespace m = std::meta;
        namespace r = std::ranges;
        namespace v = std::views;

        const auto types = std::array{m::dealias(^^Pack)...};
        const auto it    = r::find(types, m::dealias(^^T));
        if (it == types.end())
            throw m::exception("Type '"s + m::display_string_of(^^T) + "' not in pack", ^^pack, sl);

        const std::size_t idx = std::distance(types.begin(), it);
        if (r::contains(types | v::drop(idx+1), m::dealias(^^T)))
            throw m::exception("Type '"s + m::display_string_of(^^T) + "' not unique in pack", ^^pack, sl);

        return idx;
    }
    
// ----------------------------------------------------------------
// Compile-time string operations

    template<std::size_t N>
    [[nodiscard]] consteval bool AreUnique(const std::array<std::string_view, N>& arr)
    {
        auto copy = arr;
        std::ranges::sort(copy);
        return std::ranges::unique(copy).empty();
    }

    [[nodiscard]] consteval auto SortStrings(auto&&... strs)
    {
        std::array<std::string_view, sizeof...(strs)> result{strs...};
        std::ranges::sort(result);
        return result;
    }

} // namespace tagl::_detail