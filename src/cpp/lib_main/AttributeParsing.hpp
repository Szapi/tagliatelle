#pragma once

#include <charconv>
#include <chrono>
#include <optional>
#include <spanstream>
#include <string_view>
#include <system_error>

#include "AttributeCodec.hpp"
#include "EventAttributes.hpp"

namespace tagl
{

    // Converts the text of an attribute to the type that its codec can encode.
    // Returns std::nullopt if the text is invalid.

    template<class T> requires (TextAttribute<T> || StaticEnumAttribute<T> || DynamicEnumAttribute<T>)
    [[nodiscard]] auto ParseAttribute(const std::string_view text) -> std::optional<std::string_view>
    {
        return text;
    }

    template<NumberAttribute T>
    [[nodiscard]] auto ParseAttribute(const std::string_view text) -> std::optional<typename T::Representation>
    {
        typename T::Representation number{};
        const auto end = text.data() + text.size();
        const auto res = std::from_chars(text.data(), end, number);
        if (res.ec != std::errc{} || res.ptr != end)
            return std::nullopt;
        return number;
    }

    // Format: YYYY-MM-DD hh:mm:ss[.fraction], in UTC
    template<TimestampAttribute T>
    [[nodiscard]] auto ParseAttribute(const std::string_view text) -> std::optional<TimestampType>
    {
        TimestampType timestamp;
        std::ispanstream stream{text};
        stream >> std::chrono::parse("%F %T", timestamp);
        if (!stream || stream.peek() != std::ispanstream::traits_type::eof())
            return std::nullopt;
        return timestamp;
    }

} // namespace tagl
