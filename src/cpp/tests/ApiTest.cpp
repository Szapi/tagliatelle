#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "tagliatelle_api.h"

namespace
{

    using namespace std::chrono_literals;

    std::string_view View(const tagl_utf8_string_view str) { return { str.str, str.len }; }
    std::u16string_view View(const tagl_utf16_string_view str) { return { str.str, str.len }; }
    tagl_utf8_string_view ToC(const std::string_view str) { return { str.data(), str.size() }; }

    // User data of the callbacks
    struct Context
    {
        std::promise<tagl_publication> published;
        std::mutex                     mutex;
        std::vector<tagl_log_level>    logs;

        tagl_publication Wait()
        {
            auto future = published.get_future();
            REQUIRE(future.wait_for(60s) == std::future_status::ready);
            return future.get();
        }

        auto CountErrors()
        {
            std::lock_guard lock{mutex};
            return std::ranges::count(logs, tagl_log_error);
        }
    };

    void OnLog(void* userData, tagl_log_level level, tagl_utf8_string_view)
    {
        auto& context = *static_cast<Context*>(userData);
        std::lock_guard lock{context.mutex};
        context.logs.push_back(level);
    }

    void OnPublish(void* userData, tagl_publication publication)
    {
        static_cast<Context*>(userData)->published.set_value(publication);
    }

    // The line is the text of the event, and the user data is the name of the host. Skips lines that start with '#'.
    bool ParseLine(void* userData, tagl_utf8_string_view line, tagl_utf8_string_view* fields)
    {
        if (View(line).starts_with('#'))
            return false;
        fields[tagl_attribute_Host]  = ToC(static_cast<const char*>(userData));
        fields[tagl_attribute_Time]  = ToC("2026-12-27 08:00:00");
        fields[tagl_attribute_Level] = ToC("Medium");
        fields[tagl_attribute_Line]  = ToC("7");
        fields[tagl_attribute_Ratio] = ToC("0.5");
        fields[tagl_attribute_Text]  = line;
        return true; // The tag remains empty
    }

    using EnginePtr = std::unique_ptr<tagl_engine, decltype([](tagl_engine* engine) { tagl_engine_destroy(engine); })>;

    EnginePtr CreateEngine(Context& context)
    {
        const tagl_engine_args args{ .user_data = &context, .on_log = OnLog, .on_publish = OnPublish };
        EnginePtr engine{tagl_engine_create(&args)};
        REQUIRE(engine);
        return engine;
    }

} // namespace

TEST_CASE("C API imports a file and serves its events", "[Api]")
{
    // Not in ASCII, because paths should be UTF-8
    const auto path = std::filesystem::temp_directory_path()
        / std::format(L"tagliatelle_\u00e1rv\u00edz_{}", std::chrono::steady_clock::now().time_since_epoch().count());
    std::ofstream{path} << "first\n#skipped\n\xC3\xA1rv\xC3\xADz\n";
    const auto u8Path = path.u8string();
    const std::string utf8Path(u8Path.begin(), u8Path.end());

    Context context;
    const auto engine = CreateEngine(context);

    std::array<char, 3> host{"pc"};
    std::uint64_t otherID = 0, sourceID = 0;
    REQUIRE(tagl_register_event_source(engine.get(), ToC("other"), ParseLine, nullptr, &otherID));
    REQUIRE(tagl_register_event_source(engine.get(), ToC("source"), ParseLine, host.data(), &sourceID));
    CHECK(otherID != sourceID);

    const char* const paths[] = { utf8Path.c_str() };
    REQUIRE(tagl_import_files(engine.get(), sourceID, paths, 1));
    const auto publication = context.Wait();
    std::error_code ec;
    std::filesystem::remove(path, ec);

    CHECK(publication.generation == 1);
    CHECK(publication.event_count == 2);
    CHECK(context.CountErrors() == 0);

    const auto batch = tagl_get_batch(engine.get(), 0);
    REQUIRE(batch.event_count == 2);
    CHECK(batch.generation == 1);

    const auto& event = batch.events[1];
    CHECK(event.m_0_tagl_metadata.sourceID == sourceID);
    CHECK(event.m_Line == 7);
    CHECK(View(event.m_Text) == u"\u00E1rv\u00EDz");
    CHECK(View(tagl_decode_enum(engine.get(), tagl_attribute_Host, event.m_Host)) == u"pc");
    CHECK(View(tagl_decode_enum(engine.get(), tagl_attribute_Level, event.m_Level)) == u"Medium");
    CHECK(View(tagl_decode_enum(engine.get(), tagl_attribute_Tag, event.m_Tag)).empty());

    CHECK(tagl_get_batch_size() >= batch.event_count);
    CHECK(tagl_get_batch(engine.get(), 1).event_count == 0);
}

TEST_CASE("C API publishes after a failed import", "[Api]")
{
    Context context;
    const auto engine = CreateEngine(context);
    const char* const paths[] = { "missing file" };

    SECTION("Missing file")
    {
        std::uint64_t sourceID = 0;
        REQUIRE(tagl_register_event_source(engine.get(), ToC("source"), ParseLine, nullptr, &sourceID));
        REQUIRE(tagl_import_files(engine.get(), sourceID, paths, 1));
    }
    SECTION("Unknown event source")
    {
        REQUIRE(tagl_import_files(engine.get(), 1234, paths, 1));
    }

    CHECK(context.Wait().event_count == 0);
    CHECK(context.CountErrors() == 1);
}

TEST_CASE("C API reports invalid arguments", "[Api]")
{
    CHECK(tagl_engine_create(nullptr) == nullptr);
    tagl_engine_destroy(nullptr);

    Context context;
    const auto engine = CreateEngine(context);
    std::uint64_t sourceID = 0;
    CHECK_FALSE(tagl_register_event_source(engine.get(), ToC("source"), nullptr, nullptr, &sourceID));
    CHECK_FALSE(tagl_register_event_source(engine.get(), ToC("source"), ParseLine, nullptr, nullptr));
    CHECK(context.CountErrors() == 2);
}

TEST_CASE("C API callbacks are optional", "[Api]")
{
    const tagl_engine_args args{};
    const EnginePtr engine{tagl_engine_create(&args)};
    REQUIRE(engine);
    CHECK(tagl_import_files(engine.get(), 0, nullptr, 0));
}
