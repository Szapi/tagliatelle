#pragma once

#include <algorithm>
#include <compare>
#include <meta>
#include <string_view>
#include <type_traits>
#include <vector>

#include "EventAttributes.hpp"
#include "AttributeCodec.hpp"
#include "PagedArray.hpp"
#include "Permit.hpp"
#include "SizeSensitiveTextStorage.hpp"

#include "_EventClassDefinitionInclude.hpp"
#include "ReflectedApiTypes.h" // Generated from the event class definition, see _ReflectApiTypes.cpp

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

    } // namespace _detail

    // The Event Pool is the main data structure that holds all known events.
    // Events are encoded for efficient storage and filtering.
    template<class...Attrs>
        requires EventDefinition<Attrs...>
    class EventPool
    {
        struct SourceID
        {
            std::size_t value;
            auto operator<=>(const SourceID&) const = default;
        };

        using EncodedEvent = tagl_encoded_event_t;
        static_assert(_detail::IsEncodedEventOf<EncodedEvent, Attrs...>(), "ReflectedApiTypes.h does not match the event class");
        static_assert(std::is_trivially_default_constructible_v<EncodedEvent> && std::is_trivially_copyable_v<EncodedEvent>);

    public:
        EventPool() = default;
        IMMOVABLE(EventPool);

        class SourceToken
        {
        public:
            SourceToken(SourceID id, Permit<EventPool<Attrs...>>) : id{id} {}

            // Copyable
            SourceToken(const SourceToken&) = default;
            SourceToken& operator=(const SourceToken&) = default;

            // Moveable
            SourceToken(SourceToken&&) = default;
            SourceToken& operator=(SourceToken&&) = default;

            // Comparable
            auto operator<=>(const SourceToken&) const = default;

            SourceID GetID(Permit<EventPool<Attrs...>>) const { return id; }
            
        private:
            SourceID id;
        };

        // Not thread-safe!
        [[nodiscard]] SourceToken RegisterEventSource(const std::string_view info)
        {
            SourceToken token{SourceID{registeredEventSources.Size()}, Permit{this}};
            registeredEventSources.Emplace(eventSourceInfoTexts.Store(info));
            return token;
        }

    private:
        inline static constexpr std::size_t EventSourceString_SizeThreshold  = 256u;
        inline static constexpr std::size_t EventSourceString_BufferPageSize = 4096u;

        PagedArray<std::string_view, 128u> registeredEventSources{};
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
