#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "AttributeParsing.hpp"
#include "EventPool.hpp"

using namespace std::string_view_literals;

namespace
{

    using namespace tagl::test_event_class;
    using tagl::EventBatchSize;
    using tagl::ParseAttribute;
    using Pool   = tagl::EventPool;
    using Fields = std::array<std::string_view, tagl_attribute_count>;

    Fields ValidFields()
    {
        Fields fields;
        fields[tagl_attribute_Host]  = "pc";
        fields[tagl_attribute_Time]  = "2026-12-27 08:00:00.5";
        fields[tagl_attribute_Level] = "High";
        fields[tagl_attribute_Line]  = "-12";
        fields[tagl_attribute_Ratio] = "0.25";
        fields[tagl_attribute_Tag]   = "x";
        fields[tagl_attribute_Text]  = "hello";
        return fields;
    }

    std::u16string_view View(const tagl_utf16_string_view str) { return { str.str, str.len }; }

    void AddEvents(Pool& pool, const tagl::SourceToken& source, const std::size_t count)
    {
        auto expander = pool.GetExpander();
        for (std::size_t i = 0; i < count; ++i)
            REQUIRE(expander.Add(source, ValidFields()));
        pool.Merge(std::move(expander));
    }

    constexpr auto NoParser = [](std::string_view, std::span<std::string_view>) { return false; };

} // namespace

TEST_CASE("ParseAttribute converts numbers strictly", "[AttributeParsing]")
{
    CHECK(ParseAttribute<Line>("42") == 42);
    CHECK(ParseAttribute<Line>("-42") == -42);
    CHECK(ParseAttribute<Ratio>("0.25") == 0.25);
    CHECK_FALSE(ParseAttribute<Line>("").has_value());
    CHECK_FALSE(ParseAttribute<Line>("42 ").has_value());
    CHECK_FALSE(ParseAttribute<Line>("4x").has_value());
    CHECK_FALSE(ParseAttribute<Line>("99999999999").has_value());
}

TEST_CASE("ParseAttribute converts timestamps strictly", "[AttributeParsing]")
{
    using namespace std::chrono;
    constexpr auto day = sys_days{2026y / December / 27};

    CHECK(ParseAttribute<Time>("2026-12-27 08:09:10") == day + 8h + 9min + 10s);
    CHECK(ParseAttribute<Time>("2026-12-27 08:09:10.5") == day + 8h + 9min + 10s + 500ms);
    CHECK(ParseAttribute<Time>("2026-12-27 08:09:10.000001") == day + 8h + 9min + 10s + 1us);
    CHECK(ParseAttribute<Time>("1969-12-31 23:59:59") == sys_days{1970y / January / 1} - 1s);
    CHECK_FALSE(ParseAttribute<Time>("").has_value());
    CHECK_FALSE(ParseAttribute<Time>("2026-12-27").has_value());
    CHECK_FALSE(ParseAttribute<Time>("2026-13-27 08:09:10").has_value());
    CHECK_FALSE(ParseAttribute<Time>("2026-02-30 08:09:10").has_value());
    CHECK_FALSE(ParseAttribute<Time>("2026-12-27 25:09:10").has_value());
    CHECK_FALSE(ParseAttribute<Time>("2026-12-27 08:09:10 PM").has_value());
}

TEST_CASE("EventPool encodes the attributes of an event", "[EventPool]")
{
    Pool pool;
    (void)pool.RegisterEventSource("first", NoParser);
    const auto source = pool.RegisterEventSource("second", NoParser);
    AddEvents(pool, source, 2);
    pool.Publish();

    const auto batch = pool.GetBatch(0);
    REQUIRE(batch.events.size() == 2);
    const auto& event = batch.events[1];

    CHECK(event.m_0_tagl_metadata.uniqueID == 1);
    CHECK(event.m_0_tagl_metadata.sourceID == 1);
    CHECK(event.m_Time == ParseAttribute<Time>("2026-12-27 08:00:00.5")->time_since_epoch().count());
    CHECK(event.m_Line == -12);
    CHECK(event.m_Ratio == 0.25);
    CHECK(View(event.m_Text) == u"hello");
    CHECK(pool.DecodeEnum(tagl_attribute_Host, event.m_Host) == u"pc");
    CHECK(pool.DecodeEnum(tagl_attribute_Level, event.m_Level) == u"High");
    CHECK(pool.DecodeEnum(tagl_attribute_Tag, event.m_Tag) == u"x");
    CHECK(pool.DecodeEnum(tagl_attribute_Line, 0) == u"!NOT AN ENUM!");
    CHECK(pool.DecodeEnum(tagl_attribute_count, 0) == u"!NOT AN ENUM!");
}

TEST_CASE("EventPool applies the length limits of the event class", "[EventPool]")
{
    Pool pool;
    const auto source = pool.RegisterEventSource("source", NoParser);

    auto fields = ValidFields();
    fields[tagl_attribute_Host] = "computer";
    fields[tagl_attribute_Tag]  = "longer than 2";
    fields[tagl_attribute_Text] = "longer than 8 characters";

    auto expander = pool.GetExpander();
    REQUIRE(expander.Add(source, fields));
    fields[tagl_attribute_Host] = "compiler";
    REQUIRE(expander.Add(source, fields));
    pool.Merge(std::move(expander));
    pool.Publish();

    const auto events = pool.GetBatch(0).events;
    REQUIRE(events.size() == 2);
    CHECK(pool.DecodeEnum(tagl_attribute_Host, events[0].m_Host) == u"comp");
    CHECK(events[0].m_Host == events[1].m_Host);
    CHECK(pool.DecodeEnum(tagl_attribute_Tag, events[0].m_Tag) == u"longer than 2");
    CHECK(View(events[0].m_Text) == u"longer than 8 characters");
}

TEST_CASE("EventPool hides events until they are published", "[EventPool]")
{
    Pool pool;
    const auto source = pool.RegisterEventSource("source", NoParser);
    CHECK(pool.GetBatch(0).events.empty());
    CHECK(pool.GetBatch(0).generation == 0);

    AddEvents(pool, source, 3);
    CHECK(pool.GetBatch(0).events.empty());

    const auto publication = pool.Publish();
    CHECK(publication.generation == 1);
    CHECK(publication.eventCount == 3);
    CHECK(pool.GetBatch(0).generation == 1);

    const auto before = pool.GetBatch(0).events;
    AddEvents(pool, source, 2);
    CHECK(pool.GetBatch(0).events.size() == 3);

    CHECK(pool.Publish().generation == 2);
    const auto after = pool.GetBatch(0).events;
    CHECK(after.size() == 5);
    CHECK(after.data() == before.data()); // Zero-copy, and earlier batches remain valid
}

TEST_CASE("EventPool splits the events into batches", "[EventPool]")
{
    Pool pool;
    const auto source = pool.RegisterEventSource("source", NoParser);

    AddEvents(pool, source, 2 * EventBatchSize);
    pool.Publish();
    CHECK(pool.GetBatch(0).events.size() == EventBatchSize);
    CHECK(pool.GetBatch(1).events.size() == EventBatchSize);
    CHECK(pool.GetBatch(2).events.empty());
    CHECK(pool.GetBatch(static_cast<std::size_t>(-1)).events.empty());

    AddEvents(pool, source, 1);
    CHECK(pool.GetBatch(2).events.empty());
    pool.Publish();
    REQUIRE(pool.GetBatch(2).events.size() == 1);
    CHECK(pool.GetBatch(2).events[0].m_0_tagl_metadata.uniqueID == 2 * EventBatchSize);
    CHECK(pool.GetBatch(3).events.empty());
}

TEST_CASE("EventPool::Expander rejects invalid events entirely", "[EventPool]")
{
    Pool pool;
    const auto source = pool.RegisterEventSource("source", NoParser);

    auto expander = pool.GetExpander();
    auto fields   = ValidFields();
    fields[tagl_attribute_Host] = "bad"; // Comes before the invalid field, but should not be encoded
    fields[tagl_attribute_Line] = "?";
    CHECK_FALSE(expander.Add(source, fields));
    CHECK(expander.Size() == 0);

    REQUIRE(expander.Add(source, ValidFields()));
    pool.Merge(std::move(expander));
    CHECK(pool.Publish().eventCount == 1);
    CHECK(pool.DecodeEnum(tagl_attribute_Host, pool.GetBatch(0).events[0].m_Host) == u"pc");
    CHECK(pool.DecodeEnum(tagl_attribute_Host, pool.GetBatch(0).events[0].m_Host + 1) == u"!OUT OF RANGE!");
}
