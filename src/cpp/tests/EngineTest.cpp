#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "Engine.hpp"

namespace
{

    using namespace tagl;
    using namespace std::chrono_literals;

    // Fields are separated by commas, in the order of the event class
    bool SplitLine(std::string_view line, std::span<std::string_view> fields)
    {
        for (auto& field : fields)
        {
            const auto end = std::min(line.find(','), line.size());
            field = line.substr(0, end);
            line.remove_prefix(std::min(end + 1, line.size()));
        }
        return true;
    }

    std::string MakeLine(const std::size_t n)
    {
        return std::format("h{},2026-12-27 08:00:00,Low,{},0.5,tag{},text {}\n", n % 100, n, n / 20, n);
    }

    class TempFile
    {
    public:
        TempFile(const std::string_view name, const std::string_view content)
            : path{std::filesystem::temp_directory_path() / std::format("tagliatelle_test_{}_{}", std::chrono::steady_clock::now().time_since_epoch().count(), name)}
        {
            std::ofstream{path, std::ios::binary} << content;
        }
        ~TempFile() { std::error_code ec; std::filesystem::remove(path, ec); }
        TempFile(const TempFile&) = delete;
        TempFile& operator=(const TempFile&) = delete;

        std::string Path() const { return path.string(); }

    private:
        std::filesystem::path path;
    };

    // Runs an engine, and collects its log messages and publications
    class TestEngine
    {
    public:
        // Waits until the given generation is published
        Publication WaitFor(const std::uint64_t generation)
        {
            std::unique_lock lock{mutex};
            REQUIRE(changed.wait_for(lock, 60s, [&]{ return latest.generation >= generation; }));
            return latest;
        }

        std::size_t CountLogs(const logging::Level level)
        {
            std::lock_guard lock{mutex};
            return std::ranges::count(logs, level);
        }

        Engine* operator->() { return engine.get(); }

    private:
        std::mutex                  mutex;
        std::condition_variable     changed;
        Publication                 latest;
        std::vector<logging::Level> logs;

        logging::Endpoint logger{[this](const logging::Level level, auto&&)
        {
            std::lock_guard lock{mutex};
            logs.push_back(level);
        }};

        std::unique_ptr<Engine> engine = Engine::CreateAndRun({
            .logger    = logger,
            .onPublish = [this](const Publication& publication)
            {
                std::lock_guard lock{mutex};
                latest = publication;
                changed.notify_all();
            }
        }).value();
    };

} // namespace

TEST_CASE("Engine imports a file and serves its events", "[Engine]")
{
    const TempFile file{"import", "pc,2026-12-27 08:00:00,High,1,0.5,x,first\r\n"
                                  "\r\n"
                                  "pc,2026-12-27 08:00:00,High,invalid,0.5,x,second\r\n"
                                  "pc,2026-12-27 08:00:00,High,3,0.5,x,third"};
    TestEngine engine;
    const auto source = engine->RegisterEventSource("source", SplitLine);
    engine->PushMessage(commands::ImportEventsFromFiles{ source, {file.Path()} });
    CHECK(engine.WaitFor(1).eventCount == 2);

    const auto batch = engine->GetBatch(0);
    REQUIRE(batch.events.size() == 2);
    CHECK(batch.generation == 1);
    CHECK(batch.events[0].m_Line == 1);
    CHECK(batch.events[1].m_Line == 3);
    CHECK(std::string_view{batch.events[1].m_Text.str, batch.events[1].m_Text.len} == "third");
    CHECK(engine->DecodeEnum(tagl_attribute_Host, batch.events[0].m_Host) == "pc");
    CHECK(engine->GetBatch(1).events.empty());
    CHECK(engine.CountLogs(logging::Level::Warning) == 1);
    CHECK(engine.CountLogs(logging::Level::Error) == 0);
}

TEST_CASE("Engine tags events with their source", "[Engine]")
{
    const TempFile file{"source", MakeLine(0)};
    TestEngine engine;
    const auto first  = engine->RegisterEventSource("first", SplitLine);
    const auto second = engine->RegisterEventSource("second", SplitLine);
    CHECK(first != second);

    engine->PushMessage(commands::ImportEventsFromFiles{ second, {file.Path()} });
    engine->PushMessage(commands::ImportEventsFromFiles{ first, {file.Path()} });
    CHECK(engine.WaitFor(2).eventCount == 2);

    const auto events = engine->GetBatch(0).events;
    CHECK(events[0].m_0_tagl_metadata.sourceID == 1);
    CHECK(events[1].m_0_tagl_metadata.sourceID == 0);
}

TEST_CASE("Engine publishes even if a file cannot be imported", "[Engine]")
{
    const TempFile file{"valid", MakeLine(0)};
    TestEngine engine;
    const auto source = engine->RegisterEventSource("source", SplitLine);
    engine->PushMessage(commands::ImportEventsFromFiles{ source, {file.Path() + ".missing", file.Path()} });
    CHECK(engine.WaitFor(1).eventCount == 1);
    CHECK(engine.CountLogs(logging::Level::Error) == 1);
}

TEST_CASE("Engine keeps the events that precede a parser failure", "[Engine]")
{
    const TempFile file{"throwing", MakeLine(0) + MakeLine(1) + "throw\n" + MakeLine(2)};
    TestEngine engine;
    const auto source = engine->RegisterEventSource("source", [](std::string_view line, std::span<std::string_view> fields)
    {
        if (line == "throw")
            throw std::runtime_error("parser failure");
        return SplitLine(line, fields);
    });
    engine->PushMessage(commands::ImportEventsFromFiles{ source, {file.Path()} });
    CHECK(engine.WaitFor(1).eventCount == 2);
    CHECK(engine.CountLogs(logging::Level::Error) == 1);
}

// A stress test: it can reveal data races, but cannot prove that there are none
TEST_CASE("Engine serves events during an import", "[Engine]")
{
    constexpr std::size_t Lines = 100'000; // Enough for several merges

    // Both files have words that the other one does not
    std::string firstHalf, secondHalf;
    for (std::size_t n = 0; n < Lines; ++n)
    {
        firstHalf  += MakeLine(n);
        secondHalf += MakeLine(n + Lines);
    }
    const TempFile firstFile{"stress1", firstHalf};
    const TempFile secondFile{"stress2", secondHalf};

    TestEngine engine;
    const auto source = engine->RegisterEventSource("source", SplitLine);
    engine->PushMessage(commands::ImportEventsFromFiles{ source, {firstFile.Path()} });
    REQUIRE(engine.WaitFor(1).eventCount == Lines);

    // Returns the number of events that are not what they should be
    auto countErrors = [&](const std::size_t expectedCount)
    {
        std::size_t errors = 0;
        std::size_t count  = 0;
        for (std::size_t batchIndex = 0; ; ++batchIndex)
        {
            const auto events = engine->GetBatch(batchIndex).events;
            if (events.empty())
                break;
            for (const auto& event : events)
            {
                const auto n  = count++;
                const bool ok = event.m_Line == static_cast<int>(n)
                             && engine->DecodeEnum(tagl_attribute_Host, event.m_Host) == std::format("h{}", n % 100)
                             && engine->DecodeEnum(tagl_attribute_Tag, event.m_Tag) == std::format("tag{}", n / 20)
                             && std::string_view{event.m_Text.str, event.m_Text.len} == std::format("text {}", n);
                errors += !ok;
            }
        }
        return errors + (count < expectedCount);
    };

    engine->PushMessage(commands::ImportEventsFromFiles{ source, {secondFile.Path()} });
    do
    {
        REQUIRE(countErrors(Lines) == 0);
    }
    while (engine->GetBatch(0).generation < 2);

    CHECK(engine.WaitFor(2).eventCount == 2 * Lines);
    CHECK(countErrors(2 * Lines) == 0);
}
