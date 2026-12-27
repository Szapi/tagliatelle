#include "EventPool.hpp"

#include <algorithm>
#include <meta>
#include <mutex>
#include <type_traits>
#include <utility>

#include "AttributeParsing.hpp"
#include "DebugMacros.hpp"

namespace tagl
{

namespace
{

    using EncodedEvent     = tagl_encoded_event_t;
    using AttributeIndices = std::make_index_sequence<tagl_attribute_count>;

    static_assert(std::is_trivially_default_constructible_v<EncodedEvent> && std::is_trivially_copyable_v<EncodedEvent>);

    // Checks the generated struct against the event class that it was generated from
    template<class...Attrs>
    consteval bool IsEncodedEventOf(EventClass<Attrs...>)
    {
        namespace m = std::meta;

        const std::vector expected{
            m::dealias(^^tagl_event_metadata),
            m::dealias(^^typename Codec<Attrs>::EncodedType)
            ...
        };
        const auto members = m::nonstatic_data_members_of(m::dealias(^^EncodedEvent), m::access_context::current());
        return std::ranges::equal(members, expected, {}, [](const m::info member){ return m::dealias(m::type_of(member)); });
    }
    static_assert(IsEncodedEventOf(ConfiguredEventClass{}), "ReflectedApiTypes.h does not match the event class");

    // The member of the generated struct that stores the Nth attribute
    consteval std::meta::info EncodedMember(const std::size_t n)
    {
        namespace m = std::meta;
        return m::nonstatic_data_members_of(m::dealias(^^EncodedEvent), m::access_context::current()).at(n + 1u); // Metadata comes first
    }

} // namespace

///////////////////////////////////////////////////////////////////////////
// EventPool::Expander

EventPool::Expander::Expander(EventPool& pool, Permit<EventPool>)
    : codecs{std::apply([](auto&... codec){ return CodecExpanders{codec.GetExpander()...}; }, pool.codecs)}
    , firstUniqueID{pool.events.Size()}
{
}

bool EventPool::Expander::Add(const SourceToken& source, const Fields fields)
{
    return [&]<class...Attrs, std::size_t...I>(EventClass<Attrs...>, std::index_sequence<I...>)
    {
        // Parse everything first, because encoding cannot be undone
        const auto parsed = std::make_tuple(ParseAttribute<Attrs>(fields[I])...);
        if (!(std::get<I>(parsed).has_value() && ...))
            return false;

        EncodedEvent event{};
        event.m_0_tagl_metadata = {
            .uniqueID = firstUniqueID + events.size(),
            .sourceID = SourceTokenAccess::GetID(source)
        };
        ((event.[: EncodedMember(I) :] = std::get<I>(codecs).Encode(*std::get<I>(parsed))), ...);
        events.push_back(event);
        return true;
    }(ConfiguredEventClass{}, AttributeIndices{});
}

///////////////////////////////////////////////////////////////////////////
// EventPool

EventPool::Expander EventPool::GetExpander()
{
    return { *this, Permit{this} };
}

void EventPool::Merge(Expander&& expander)
{
    std::unique_lock lock{mutex};
    ASSERT(expander.firstUniqueID == events.Size(), "Trying to merge an outdated event pool expander");

    [&]<std::size_t...I>(std::index_sequence<I...>)
    {
        (std::get<I>(codecs).Merge(std::move(std::get<I>(expander.codecs))), ...);
    }(AttributeIndices{});

    for (const auto& event : expander.events)
        events.Emplace(event);
}

Publication EventPool::Publish()
{
    std::unique_lock lock{mutex};
    ++published.generation;
    published.eventCount = events.Size();
    return published;
}

EventBatch EventPool::GetBatch(const std::size_t batchIndex) const
{
    std::shared_lock lock{mutex};
    const auto fullBatches = published.eventCount / EventBatchSize;
    const auto remainder   = published.eventCount % EventBatchSize;

    std::span<const EncodedEvent> batch{};
    if (batchIndex < fullBatches)
        batch = events.PageItems(batchIndex);
    else if (batchIndex == fullBatches && remainder != 0)
        batch = events.PageItems(batchIndex).first(remainder);

    return { .generation = published.generation, .events = batch };
}

std::u16string_view EventPool::DecodeEnum(const std::size_t attribute, const std::uint64_t encoded) const
{
    std::u16string_view text = u"!NOT AN ENUM!";
    auto decodeWith = [&]<class Attr>(const Codec<Attr>& codec)
    {
        if constexpr (StaticEnumAttribute<Attr> || DynamicEnumAttribute<Attr>)
            text = codec.Decode(encoded);
    };

    std::shared_lock lock{mutex};
    [&]<std::size_t...I>(std::index_sequence<I...>)
    {
        ((I == attribute ? decodeWith(std::get<I>(codecs)) : void()), ...);
    }(AttributeIndices{});
    return text;
}

SourceToken EventPool::RegisterEventSource(const std::string_view info, EventParser parser)
{
    std::unique_lock lock{mutex};
    const auto token = SourceTokenAccess::Create(eventSources.Size());
    eventSources.Emplace(eventSourceInfoTexts.Store(info), std::move(parser));
    return token;
}

const EventParser& EventPool::GetParser(const SourceToken& source) const
{
    std::shared_lock lock{mutex};
    return eventSources.At(SourceTokenAccess::GetID(source)).parser;
}

} // namespace tagl
