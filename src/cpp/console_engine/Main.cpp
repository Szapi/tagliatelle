#include "tagliatelle_api.h"

#include "LoggingUtils.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <clocale>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// Development aid for the engine: imports text files and prints the resulting events.
// Uses the engine only through its C API, just like the UI.
//
// Each line of the input is an event:
//   TimeStamp | Severity | Host | Executable | ProcessID | ThreadID | Message
//
// Events are written to stdout, log messages to stderr.

namespace
{

    // The message is the last one, so it can contain the separator
    constexpr std::array InputColumns {
        tagl_attribute_TimeStamp,
        tagl_attribute_Severity,
        tagl_attribute_Host,
        tagl_attribute_Executable,
        tagl_attribute_ProcessID,
        tagl_attribute_ThreadID,
        tagl_attribute_Message
    };
    static_assert(InputColumns.size() == tagl_attribute_count);

    // User data of the engine callbacks
    struct Context
    {
        std::ofstream logFile{"N:\\Kukaba_vele\\test.log"};
        std::promise<tagl_publication> published; // There is one publication for each import
    };

    struct EngineDeleter
    {
        void operator()(tagl_engine* const engine) const { tagl_engine_destroy(engine); }
    };
    using EnginePtr = std::unique_ptr<tagl_engine, EngineDeleter>;

    std::string_view ToCpp(const tagl_utf8_string_view str) { return { str.str, str.len }; }
    tagl_utf8_string_view ToC  (const std::string_view str) { return { .str = str.data(), .len = str.size() }; }

    std::string_view Trim(std::string_view str)
    {
        str.remove_prefix(std::min(str.find_first_not_of(" \t"), str.size()));
        str.remove_suffix(str.size() - (str.find_last_not_of(" \t") + 1u));
        return str;
    }

    std::string ToUtf8(const std::filesystem::path& text)
    {
        const auto utf8 = text.u8string();
        return { utf8.begin(), utf8.end() };
    }

    std::string ToUtf8(const tagl_utf16_string_view text)
    {
        return ToUtf8(std::filesystem::path{std::u16string_view{text.str, text.len}});
    }

    // Converts a command line argument to UTF-8, using the current locale
    std::string ArgToUtf8(const char* const arg)
    {
        std::wstring wide(std::string_view{arg}.size(), L'\0');
        const auto length = std::mbstowcs(wide.data(), arg, wide.size());
        if (length == static_cast<std::size_t>(-1))
            throw std::runtime_error("Invalid character in the command line");
        wide.resize(length);
        return ToUtf8(std::filesystem::path{wide});
    }

    void OnLog(void* const userData, const tagl_log_level level, const tagl_utf8_string_view message)
    {
        using namespace tagl::logging;
        std::array<char, 64> buf;
        const auto header = MakeStandardLogEntryHeader(static_cast<Level>(level), buf);
        CreateSynchronizedNode(std::cerr, static_cast<Context*>(userData)->logFile)(header, ToCpp(message), '\n');
    }

    void OnPublish(void* const userData, const tagl_publication publication)
    {
        static_cast<Context*>(userData)->published.set_value(publication);
    }

    bool ParseLine(void*, const tagl_utf8_string_view input, tagl_utf8_string_view* const fields)
    {
        auto line = ToCpp(input);
        for (const auto column : InputColumns)
        {
            if (column == InputColumns.back())
            {
                fields[column] = ToC(Trim(line));
                break;
            }

            const auto separator = line.find('|');
            if (separator == std::string_view::npos)
                return false;
            fields[column] = ToC(Trim(line.substr(0, separator)));
            line.remove_prefix(separator + 1u);
        }
        return true;
    }

    void PrintEvent(const tagl_engine* const engine, const tagl_encoded_event_t& event)
    {
        using Clock = std::chrono::system_clock;
        std::cout << std::format(
            "{:%F %T} | {} | {} | {} | {} | {} | {}\n",
            Clock::time_point{Clock::duration{event.m_TimeStamp}},
            ToUtf8(tagl_decode_enum(engine, tagl_attribute_Severity, event.m_Severity)),
            ToUtf8(tagl_decode_enum(engine, tagl_attribute_Host, event.m_Host)),
            ToUtf8(tagl_decode_enum(engine, tagl_attribute_Executable, event.m_Executable)),
            event.m_ProcessID,
            event.m_ThreadID,
            ToUtf8(event.m_Message)
        );
    }

    int Run(const std::span<const char* const> args)
    {
        std::vector<std::string> paths;
        std::ranges::transform(args, std::back_inserter(paths), ArgToUtf8);
        std::vector<const char*> pathPtrs;
        std::ranges::transform(paths, std::back_inserter(pathPtrs), &std::string::c_str);

        Context context;
        const tagl_engine_args engineArgs { .user_data = &context, .on_log = OnLog, .on_publish = OnPublish };
        const EnginePtr engine{tagl_engine_create(&engineArgs)};
        if (!engine)
            return EXIT_FAILURE;

        std::uint64_t sourceID = 0;
        if (!tagl_register_event_source(engine.get(), ToC("Console input"), ParseLine, nullptr, &sourceID)
            || !tagl_import_files(engine.get(), sourceID, pathPtrs.data(), pathPtrs.size()))
            return EXIT_FAILURE;

        const auto publication = context.published.get_future().get();
        for (std::uint64_t batchIndex = 0; ; ++batchIndex)
        {
            const auto batch = tagl_get_batch(engine.get(), batchIndex);
            if (batch.event_count == 0)
                break;
            for (const auto& event : std::span{batch.events, batch.event_count})
                PrintEvent(engine.get(), event);
        }
        std::cout.flush();

        return publication.event_count == 0 ? EXIT_FAILURE : EXIT_SUCCESS;
    }

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        std::cerr << "Usage: console_engine <file>...\n";
        return EXIT_FAILURE;
    }

    std::setlocale(LC_CTYPE, ""); // For the encoding of the command line
    try
    {
        return Run(std::span{argv + 1, argv + argc});
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return EXIT_FAILURE;
    }
}
