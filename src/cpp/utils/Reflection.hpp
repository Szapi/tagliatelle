#pragma once

#include <algorithm>
#include <meta>
#include <string_view>
#include <source_location>
#include <string>

namespace tagliatelle
{
    
    [[nodiscard]] consteval auto MemberByName(std::meta::info closure,
                                              std::string_view name,
                                              std::source_location sl = std::source_location::current())
        -> std::meta::info
    {
        namespace m  = std::meta;
        auto members = m::members_of(closure, m::access_context::unchecked());
        auto it      = std::ranges::find(members, name, &m::identifier_of);
        if (it == members.end())
            throw m::exception(std::string{"Member not found: '"} + name + "'", closure, sl);
        return *it;
    }

} // namespace tagliatelle
