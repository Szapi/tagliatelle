#pragma once

#include <meta>
#include <ranges>
#include <source_location>
#include <string_view>
#include <string>

namespace tagl
{
    
    [[nodiscard]] consteval auto MemberByName(const std::meta::info closure,
                                              const std::string_view name,
                                              const std::source_location sl = std::source_location::current())
        -> std::meta::info
    {
        namespace m = std::meta;

        for (auto mem : m::members_of(closure, m::access_context::unchecked()) | std::views::filter(&m::has_identifier))
            if (name == m::identifier_of(mem))
                return mem;
        throw m::exception(std::string{"Member not found: '"} + name + "'", closure, sl);
    }

} // namespace tagl
