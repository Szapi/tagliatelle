#pragma once

#include <atomic>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <queue>
#include <string>
#include <string_view>
#include <thread>
#include <variant>

#include "ClassUtils.hpp"
#include "EventBatch.hpp"
#include "EventPool.hpp"
#include "EventSource.hpp"
#include "LoggingEndpoint.hpp"
#include "MainCommands.hpp"
#include "MutexGuarded.hpp"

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
    // Clients can only use it through the C API, see tagliatelle_api.h.
    class Engine
    {
    public:
        static std::expected<std::unique_ptr<Engine>, std::string> CreateAndRun(const EngineArgs&);

        Engine(const EngineArgs&); // Use the factory method to instantiate!
        ~Engine();
        IMMOVABLE(Engine);

        using Message = std::variant<
            tagl::commands::ImportEventsFromFiles,
            tagl::commands::ClearEventPool,
            tagl::commands::Shutdown
        >;

        void PushMessage(Message message);

        // The members below can be called from any thread

        [[nodiscard]] SourceToken RegisterEventSource(std::string_view info, EventParser parser);

        // Batch N contains the published events from index N * EventBatchSize.
        // Returns no events if the index is out of range.
        [[nodiscard]] EventBatch GetBatch(std::size_t batchIndex) const;

        // Returns the text of a static or dynamic enum attribute, which remains valid as long as the Engine exists
        [[nodiscard]] std::string_view DecodeEnum(tagl_attribute attribute, std::uint64_t encoded) const;

    private:
        void PopAndHandleMessage();

        void ImportEvents(const commands::ImportEventsFromFiles& command);
        void ImportFile(const SourceToken& source, const std::string& path);
        void PublishEvents();

    private:
        logging::Endpoint& logger;
        const std::function<void(const Publication&)> onPublish;
        ConfiguredEventPool eventPool{};
        MutexGuarded<std::queue<Message>> messageQueue{};
        std::atomic_flag pendingMessage;
        std::unique_ptr<std::jthread> mainMessageThread; // Uses the other members, so it must be the last one
    };

} // namespace tagl
