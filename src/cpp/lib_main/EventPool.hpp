#pragma once

#include <algorithm>
#include <mutex>
#include <meta>
#include <shared_mutex>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "EventAttributes.hpp"
#include "EventBatch.hpp"
#include "EventSource.hpp"
#include "AttributeCodec.hpp"
#include "AttributeParsing.hpp"
#include "PagedArray.hpp"
#include "Permit.hpp"
#include "SizeSensitiveTextStorage.hpp"

#include "_EventClassDefinitionInclude.hpp"

namespace tagl
{

    namespace _detail
    {

        // Checks the generated struct against the attributes that it was generated from
        template<class Encoded, class...Attrs>
        consteval bool IsEncodedEventOf()
        {
            namespace m = std::meta;

            const std::vector expected{
                m::dealias(^^tagl_event_metadata),
                m::dealias(^^typename Codec<Attrs>::EncodedType)
                ...
            };
            const auto members = m::nonstatic_data_members_of(m::dealias(^^Encoded), m::access_context::current());
            return std::ranges::equal(members, expected, {}, [](const m::info member){ return m::dealias(m::type_of(member)); });
        }

        // The member of the generated struct that stores the Nth attribute
        template<class Encoded>
        consteval std::meta::info EncodedMember(const std::size_t n)
        {
            namespace m = std::meta;
            return m::nonstatic_data_members_of(m::dealias(^^Encoded), m::access_context::current()).at(n + 1u); // Metadata comes first
        }

    } // namespace _detail

    // The key to the contents of source tokens
    class SourceTokenAccess
    {
    public:
        static SourceToken   Create(const std::uint64_t id)      { return { id, Permit<SourceTokenAccess>{nullptr} }; }
        static std::uint64_t GetID (const SourceToken& token)    { return token.GetID(Permit<SourceTokenAccess>{nullptr}); }
    };

    // The Event Pool is the main data structure that holds all known events.
    // Events are encoded for efficient storage and filtering.
    //
    // New events are collected by an Expander without locking the pool, which is only locked while they are merged.
    // The pool never moves or changes the events that it already has, so views of them need no locking.
    template<class...Attrs>
        requires EventDefinition<Attrs...>
    class EventPool
    {
        using EncodedEvent = tagl_encoded_event_t;
        static_assert(_detail::IsEncodedEventOf<EncodedEvent, Attrs...>(), "ReflectedApiTypes.h does not match the event class");
        static_assert(std::is_trivially_default_constructible_v<EncodedEvent> && std::is_trivially_copyable_v<EncodedEvent>);

        using AttributeIndices = std::index_sequence_for<Attrs...>;

    public:
        EventPool() = default;
        IMMOVABLE(EventPool);

        using Fields = std::span<const std::string_view, sizeof...(Attrs)>;

        // Encodes new events without disturbing the readers of the pool.
        // There can be only one at a time, and it has to be merged to add the events to the pool.
        class Expander
        {
            friend class EventPool;
        public:
            Expander(EventPool& pool, Permit<EventPool>)
                : codecs{std::apply([](auto&... codec){ return CodecExpanders{codec.GetExpander()...}; }, pool.codecs)}
                , firstUniqueID{pool.events.Size()}
            {
            }

            MOVE_ONLY(Expander);

            // Returns false and adds nothing if any of the fields is invalid
            [[nodiscard]] bool Add(const SourceToken& source, const Fields fields)
            {
                return Add(source, fields, AttributeIndices{});
            }

            [[nodiscard]] std::size_t Size() const { return events.size(); }

        private:
            using CodecExpanders = std::tuple<typename Codec<Attrs>::Expander...>;

            template<std::size_t...I>
            bool Add(const SourceToken& source, const Fields fields, std::index_sequence<I...>)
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
                ((event.[: _detail::EncodedMember<EncodedEvent>(I) :] = std::get<I>(codecs).Encode(*std::get<I>(parsed))), ...);
                events.push_back(event);
                return true;
            }

            CodecExpanders            codecs;
            std::vector<EncodedEvent> events;
            std::size_t               firstUniqueID;
        };

        [[nodiscard]] Expander GetExpander() { return { *this, Permit{this} }; }

        // The merged events remain hidden from the readers until they are published
        void Merge(Expander&& expander)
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

        Publication Publish()
        {
            std::unique_lock lock{mutex};
            ++published.generation;
            published.eventCount = events.Size();
            return published;
        }

        // Returns no events if the index is out of range
        [[nodiscard]] EventBatch GetBatch(const std::size_t batchIndex) const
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

        // Returns the text of a static or dynamic enum attribute
        [[nodiscard]] std::string_view DecodeEnum(const std::size_t attribute, const std::uint64_t encoded) const
        {
            std::string_view text = "!NOT AN ENUM!";
            auto decodeWith = [&]<class Attr>(const Codec<Attr>& codec)
            {
                if constexpr (StaticEnumAttribute<Attr> || DynamicEnumAttribute<Attr>)
                    text = codec.Decode(encoded);
            };

            std::shared_lock lock{mutex};
            [&]<std::size_t...I>(std::index_sequence<I...>)
            {
                ((I == attribute ? decodeWith.template operator()<Attrs>(std::get<I>(codecs)) : void()), ...);
            }(AttributeIndices{});
            return text;
        }

        [[nodiscard]] SourceToken RegisterEventSource(const std::string_view info, EventParser parser)
        {
            std::unique_lock lock{mutex};
            const auto token = SourceTokenAccess::Create(eventSources.Size());
            eventSources.Emplace(eventSourceInfoTexts.Store(info), std::move(parser));
            return token;
        }

        // The returned reference remains valid as long as the pool exists
        [[nodiscard]] const EventParser& GetParser(const SourceToken& source) const
        {
            std::shared_lock lock{mutex};
            return eventSources.At(SourceTokenAccess::GetID(source)).parser;
        }

    private:
        inline static constexpr std::size_t EventSourceString_SizeThreshold  = 256u;
        inline static constexpr std::size_t EventSourceString_BufferPageSize = 4096u;

        struct EventSource
        {
            std::string_view info;
            EventParser      parser;
        };

        mutable std::shared_mutex mutex;

        std::tuple<Codec<Attrs>...>              codecs;
        PagedArray<EncodedEvent, EventBatchSize> events;
        Publication                              published;

        PagedArray<EventSource, 128u> eventSources;
        SizeSensitiveTextStorage<
            EventSourceString_SizeThreshold,
            EventSourceString_BufferPageSize
        > eventSourceInfoTexts;
    };

    // The event pool specialized on the event class that this library is built with
    using ConfiguredEventPool = EventPool<TAGLIATELLE_EVENT_CLASS>;

    // Instantiated in EventPool.cpp
    extern template class EventPool<TAGLIATELLE_EVENT_CLASS>;

} // namespace tagl
