#pragma once

#include <expected>
#include <memory>
#include <string>
#include <variant>

#include "ClassUtils.hpp"
#include "ExportDefs.h"
#include "LoggingEndpoint.hpp"
#include "MainCommands.hpp"

namespace tagl
{

    struct EngineArgs
    {
        logging::Endpoint& logger;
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

    private:
        // Hides everything that depends on the event class from the client
        struct Impl;
        std::unique_ptr<Impl> impl;
    };

} // namespace tagl
