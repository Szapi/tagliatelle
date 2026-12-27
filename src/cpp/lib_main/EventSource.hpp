#pragma once

#include <compare>
#include <cstdint>
#include <functional>
#include <span>
#include <string_view>

#include "Permit.hpp"

namespace tagl
{

    // Splits a line of input into the text of the event attributes. Returns false to skip the line.
    //
    // Fields are indexed by tagl_attribute (see ReflectedApiTypes.h), and are initially empty.
    // They are not copied until the parser returns, so they should refer to the line or to static text.
    // Format of timestamps: YYYY-MM-DD hh:mm:ss[.fraction], in UTC.
    //
    // Parsers are called on the main message thread of the Engine.
    using EventParser = std::function<bool(std::string_view line, std::span<std::string_view> fields)>;

    class SourceTokenAccess;

    // Identifies a registered event source. Its content is only accessible through SourceTokenAccess.
    class SourceToken
    {
    public:
        SourceToken(std::uint64_t id, Permit<SourceTokenAccess>) : id{id} {}

        // Comparable
        auto operator<=>(const SourceToken&) const = default;

        std::uint64_t GetID(Permit<SourceTokenAccess>) const { return id; }

    private:
        std::uint64_t id;
    };

} // namespace tagl
