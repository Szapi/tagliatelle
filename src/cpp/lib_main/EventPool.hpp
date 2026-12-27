#pragma once

#include <cstddef>
#include <cstdint>
#include <shared_mutex>
#include <span>
#include <string_view>
#include <tuple>
#include <vector>

#include "AttributeCodec.hpp"
#include "ClassUtils.hpp"
#include "EventBatch.hpp"
#include "EventSource.hpp"
#include "PagedArray.hpp"
#include "Permit.hpp"
#include "SizeSensitiveTextStorage.hpp"

#include "_EventClassDefinitionInclude.hpp"

namespace tagl
{

    namespace _detail
    {

        template<class> struct CodecsOf;

        template<class...Attrs>
        struct CodecsOf<EventClass<Attrs...>>
        {
            using Codecs    = std::tuple<Codec<Attrs>...>;
            using Expanders = std::tuple<typename Codec<Attrs>::Expander...>;
        };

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
    class EventPool
    {
    public:
        EventPool() = default;
        IMMOVABLE(EventPool);

        // The text of each attribute in valid UTF-8, indexed by tagl_attribute
        using Fields = std::span<const std::string_view, tagl_attribute_count>;

        // Encodes new events without disturbing the readers of the pool.
        // There can be only one at a time, and it has to be merged to add the events to the pool.
        class Expander
        {
            friend class EventPool;
        public:
            Expander(EventPool& pool, Permit<EventPool>);
            MOVE_ONLY(Expander);

            // Returns false and adds nothing if any of the fields is invalid
            [[nodiscard]] bool Add(const SourceToken& source, Fields fields);

            [[nodiscard]] std::size_t Size() const { return events.size(); }

        private:
            using CodecExpanders = _detail::CodecsOf<ConfiguredEventClass>::Expanders;

            CodecExpanders                    codecs;
            std::vector<tagl_encoded_event_t> events;
            std::size_t                       firstUniqueID;
        };

        [[nodiscard]] Expander GetExpander();

        // The merged events remain hidden from the readers until they are published
        void Merge(Expander&& expander);

        Publication Publish();

        // Returns no events if the index is out of range
        [[nodiscard]] EventBatch GetBatch(std::size_t batchIndex) const;

        // Returns the text of a static or dynamic enum attribute
        [[nodiscard]] std::u16string_view DecodeEnum(std::size_t attribute, std::uint64_t encoded) const;

        [[nodiscard]] SourceToken RegisterEventSource(std::string_view info, EventParser parser);

        // The returned reference remains valid as long as the pool exists
        [[nodiscard]] const EventParser& GetParser(const SourceToken& source) const;

    private:
        inline static constexpr std::size_t EventSourceString_SizeThreshold  = 256u;
        inline static constexpr std::size_t EventSourceString_BufferPageSize = 4096u;

        struct EventSource
        {
            std::string_view info;
            EventParser      parser;
        };

        mutable std::shared_mutex mutex;

        _detail::CodecsOf<ConfiguredEventClass>::Codecs  codecs;
        PagedArray<tagl_encoded_event_t, EventBatchSize> events;
        Publication                                      published;

        PagedArray<EventSource, 128u> eventSources;
        SizeSensitiveTextStorage<
            EventSourceString_SizeThreshold,
            EventSourceString_BufferPageSize
        > eventSourceInfoTexts;
    };

} // namespace tagl
