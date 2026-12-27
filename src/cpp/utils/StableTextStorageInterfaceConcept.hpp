#pragma once

#include <concepts>
#include <string_view>

namespace tagl::concepts
{

    template<class T, class Char = char>
    concept StableTextStorageInterface = requires (T& t, std::basic_string_view<Char> sv)
    {
        { t.Store(sv) } -> std::same_as<std::basic_string_view<Char>>;
        requires std::copyable<T>;
    };

} // namespace tagl::concepts
