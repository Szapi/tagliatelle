#include "Engine.hpp"

#include "LoggingUtils.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <format>
#include <fstream>
#include <future>
#include <iostream>
#include <span>
#include <string_view>

// Development aid for the Engine: imports text files and prints the resulting events.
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

    std::string_view Trim(std::string_view str)
    {
        str.remove_prefix(std::min(str.find_first_not_of(" \t"), str.size()));
        str.remove_suffix(str.size() - (str.find_last_not_of(" \t") + 1u));
        return str;
    }

    bool ParseLine(std::string_view line, std::span<std::string_view> fields)
    {
        for (const auto column : InputColumns)
        {
            if (column == InputColumns.back())
            {
                fields[column] = Trim(line);
                break;
            }

            const auto separator = line.find('|');
            if (separator == std::string_view::npos)
                return false;
            fields[column] = Trim(line.substr(0, separator));
            line.remove_prefix(separator + 1u);
        }
        return true;
    }

    void PrintEvent(const tagl::Engine& engine, const tagl_encoded_event_t& event)
    {
        using Clock = std::chrono::system_clock;
        std::cout << std::format(
            "{:%F %T} | {} | {} | {} | {} | {} | {}\n",
            Clock::time_point{Clock::duration{event.m_TimeStamp}},
            engine.DecodeEnum(tagl_attribute_Severity, event.m_Severity),
            engine.DecodeEnum(tagl_attribute_Host, event.m_Host),
            engine.DecodeEnum(tagl_attribute_Executable, event.m_Executable),
            event.m_ProcessID,
            event.m_ThreadID,
            std::string_view{event.m_Message.str, event.m_Message.len}
        );
    }

} // namespace

int main(int argc, char** argv)
{
    using namespace tagl;

    if (argc < 2)
    {
        std::cerr << "Usage: console_engine <file>...\n";
        return EXIT_FAILURE;
    }

    std::ofstream logFile{"N:\\Kukaba_vele\\test.log"};
    auto logNode = logging::CreateSynchronizedNode(std::cerr, logFile);
    logging::Endpoint endpoint{
        [&](auto level, auto&& getMsg)
        {
            std::array<char, 64> buf;
            const auto header = logging::MakeStandardLogEntryHeader(level, buf);
            logNode(header, getMsg(), '\n');
        }
    };

    // There is one publication for each import command
    std::promise<Publication> published;
    EngineArgs args {
        .logger    = endpoint,
        .onPublish = [&](const Publication& publication) { published.set_value(publication); }
    };

    auto engine = Engine::CreateAndRun(args);
    if (!engine)
    {
        endpoint.Fatal(engine.error());
        return EXIT_FAILURE;
    }

    const auto source = (*engine)->RegisterEventSource("Console input", ParseLine);
    (*engine)->PushMessage(commands::ImportEventsFromFiles{ .source = source, .filePaths{argv + 1, argv + argc} });

    const auto publication = published.get_future().get();
    for (std::size_t batchIndex = 0; ; ++batchIndex)
    {
        const auto batch = (*engine)->GetBatch(batchIndex);
        if (batch.events.empty())
            break;
        for (const auto& event : batch.events)
            PrintEvent(**engine, event);
    }
    std::cout.flush();

    return publication.eventCount == 0 ? EXIT_FAILURE : EXIT_SUCCESS;
}
