#pragma once

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <variant>

#include "ClassUtils.hpp"
#include "EventBatch.hpp"
#include "EventSource.hpp"
#include "ExportDefs.h"
#include "LoggingEndpoint.hpp"
#include "MainCommands.hpp"

namespace tagl
{

    struct EngineArgs
    {
        logging::Endpoint& logger;

        // Called on the main message thread of the Engine, even while the Engine is being destroyed.
        // It should only notify the consumers, which can then request the events by calling GetBatch().
        std::function<void(const Publication&)> onPublish = {};
    };

    // This class is the main entry point for the backend logic.
    // It runs the main message loop to perform commands for the frontend.
    // Only the members marked with TAGLIATELLE_API are exported from the shared library.
    class Engine
    {
    public:
        TAGLIATELLE_API static std::expected<std::unique_ptr<Engine>, std::string> CreateAndRun(const EngineArgs&);

        Engine(const EngineArgs&); // Use the factory method to instantiate!
        TAGLIATELLE_API ~Engine();
        IMMOVABLE(Engine);

        using Message = std::variant<
            tagl::commands::ImportEventsFromFiles,
            tagl::commands::ClearEventPool,
            tagl::commands::Shutdown
        >;

        TAGLIATELLE_API void PushMessage(Message message);

        // The members below can be called from any thread

        [[nodiscard]] TAGLIATELLE_API SourceToken RegisterEventSource(std::string_view info, EventParser parser);

        // Batch N contains the published events from index N * EventBatchSize.
        // Returns no events if the index is out of range.
        [[nodiscard]] TAGLIATELLE_API EventBatch GetBatch(std::size_t batchIndex) const;

        // Returns the text of a static or dynamic enum attribute, which remains valid as long as the Engine exists
        [[nodiscard]] TAGLIATELLE_API std::string_view DecodeEnum(tagl_attribute attribute, std::uint64_t encoded) const;

    private:
        // Hides everything that depends on the event class from the client
        struct Impl;
        std::unique_ptr<Impl> impl;
    };

} // namespace tagl
