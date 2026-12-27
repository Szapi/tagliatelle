#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>

#include "ReflectedApiTypes.h" // Generated from the event class definition, see _ReflectApiTypes.cpp

namespace tagl
{

    // Number of events in a full batch. The event pool stores each batch in one page of up to 64 KB.
    inline constexpr std::size_t EventBatchSize = std::bit_floor((64u * 1024u) / sizeof(tagl_encoded_event_t));

    // Tells the consumers that there is something new to request
    struct Publication
    {
        std::uint64_t generation = 0; // Increases with each publication
        std::size_t   eventCount = 0; // Total number of published events
    };

    // A zero-copy view of published events, which remains valid as long as the Engine exists
    struct EventBatch
    {
        std::uint64_t generation; // The latest publication at the time of the request
        std::span<const tagl_encoded_event_t> events;
    };

} // namespace tagl
