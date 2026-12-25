#pragma once

#include <algorithm>
#include <chrono>
#include <iterator>
#include <ranges>
#include <syncstream>
#include <utility>

#include "LoggingEndpoint.hpp"
#include "DebugMacros.hpp"

namespace tagl::logging
{

    inline constexpr std::string_view ToString(const Level level)
    {
        using namespace std::string_view_literals;
        switch (level)
        {
            case Level::Debug:   return "Debug"sv;
            case Level::Info:    return "Info"sv;
            case Level::Warning: return "Warning"sv;
            case Level::Error:   return "Error"sv;
            case Level::Fatal:   return "Fatal"sv;
            default:             break;
        }
        ASSERT(false, F_("Invalid logging level: {}", std::to_underlying(level)));
        return {};
    }


    inline constexpr std::array ValidLevels {
        Level::Debug,
        Level::Info,
        Level::Warning,
        Level::Error,
        Level::Fatal
    };


    std::string_view MakeStandardLogEntryHeader(const Level level, auto& buf)
    {
        const auto time = std::chrono::system_clock::now();

        namespace r = std::ranges;
        namespace v = std::views;

        auto paddedLevel = std::string(
            r::max(ValidLevels | v::transform(ToString) | v::transform(&std::string_view::length)),
            ' '
        );
        r::copy(ToString(level), paddedLevel.begin());

        const auto res = std::format_to_n(buf.begin(), buf.size(), "{0:%F %T} | {1:s} | ", time, paddedLevel);
        return { buf.begin(), std::min<std::size_t>(buf.size(), res.size) };
    }


    template<class S, class Dst>
    concept StreamableTo = requires(Dst dst, const S& s)
    {
        dst << s;
    };

    template<class S, class...Dst>
    concept StreamableToAll = (StreamableTo<S, Dst> && ...);

    auto CreateSynchronizedNode(std::derived_from<std::ostream> auto& ...streams)
    {
        return [&](StreamableToAll<decltype(streams)...> auto&&... msgParts)
        {
            auto streamTo = [&msgParts...](auto& ostream)
            {
                (std::osyncstream(ostream) << ... << msgParts) << std::flush;
            };
            (streamTo(streams), ...);
        };
    }

} // namespace tagl::logging
