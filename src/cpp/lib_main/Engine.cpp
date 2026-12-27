#include "Engine.hpp"

#include <array>
#include <atomic>
#include <exception>
#include <fstream>
#include <queue>
#include <set>
#include <stdexcept>
#include <thread>

#include "EventPool.hpp"
#include "FormatUtils.hpp"
#include "MutexGuarded.hpp"
#include "Utils.hpp"

namespace tagl
{

namespace
{
    // Import merges the new events in chunks of this size, so that readers are never locked out for long
    constexpr std::size_t MergeThreshold = 64u * EventBatchSize;
}

struct Engine::Impl
{
    Impl(const EngineArgs&);
    ~Impl();
    IMMOVABLE(Impl);

    void PushMessage(Message message);
    void PopAndHandleMessage();

    void ImportEvents(const commands::ImportEventsFromFiles& command);
    void ImportFile(const SourceToken& source, const std::string& path);
    void PublishEvents();

    logging::Endpoint& logger;
    const std::function<void(const Publication&)> onPublish;
    ConfiguredEventPool eventPool{};
    MutexGuarded<std::queue<Message>> messageQueue{};
    std::atomic_flag pendingMessage;
    std::unique_ptr<std::jthread> mainMessageThread; // Uses the other members, so it must be the last one
};

///////////////////////////////////////////////////////////////////////////
// Engine

std::expected<std::unique_ptr<Engine>, std::string> Engine::CreateAndRun(const EngineArgs& args)
{
    return std::make_unique<Engine>(args);
}

Engine::Engine(const EngineArgs& args) : impl{std::make_unique<Impl>(args)} {}

Engine::~Engine() = default;

void Engine::PushMessage(Message message)
{
    impl->PushMessage(std::move(message));
}

SourceToken Engine::RegisterEventSource(const std::string_view info, EventParser parser)
{
    return impl->eventPool.RegisterEventSource(info, std::move(parser));
}

EventBatch Engine::GetBatch(const std::size_t batchIndex) const
{
    return impl->eventPool.GetBatch(batchIndex);
}

std::string_view Engine::DecodeEnum(const tagl_attribute attribute, const std::uint64_t encoded) const
{
    return impl->eventPool.DecodeEnum(attribute, encoded);
}

///////////////////////////////////////////////////////////////////////////
// Engine::Impl

Engine::Impl::Impl(const EngineArgs& args) : logger{args.logger}, onPublish{args.onPublish}
{
    logger.Info("Engine created");
    this->mainMessageThread = std::make_unique<std::jthread>([&](std::stop_token stopToken) -> void
    {
        while(true)
        {
            pendingMessage.wait(false);
            if (stopToken.stop_requested())
                return;

            PopAndHandleMessage();
        }
    });
}

Engine::Impl::~Impl()
{
    PushMessage(tagl::commands::Shutdown{});
    mainMessageThread->join();
    mainMessageThread.reset();
    logger.Info("Engine destroyed");
}

void Engine::Impl::PushMessage(Message message)
{
    messageQueue([&](std::queue<Message>& queue)
    {
        queue.emplace(std::move(message));
        pendingMessage.test_and_set();
    });
    pendingMessage.notify_one();
}

void Engine::Impl::PopAndHandleMessage()
{
    const auto message = messageQueue([&](std::queue<Message>& queue) -> Message
    {
        Message message = std::move(queue.front());
        queue.pop();
        if (queue.empty())
            pendingMessage.clear();
        return message;
    });

    if (std::holds_alternative<tagl::commands::Shutdown>(message))
    {
        logger.Info("Engine shutdown requested");
        mainMessageThread->request_stop();
        pendingMessage.test_and_set();
        return;
    }

    if (const auto* const command = std::get_if<tagl::commands::ImportEventsFromFiles>(&message))
    {
        ImportEvents(*command);
        return;
    }

    // TODO handle ClearEventPool
}

void Engine::Impl::ImportEvents(const commands::ImportEventsFromFiles& command)
{
    // Import in a predictable order
    for (const auto& path : std::set<std::string>(command.filePaths.begin(), command.filePaths.end()))
    {
        try
        {
            ImportFile(command.source, path);
        }
        catch (const std::exception& e)
        {
            logger.Error(F_("Failed to import '{}': {}", path, e.what()));
        }
    }

    // Consumers may be waiting for the result, so publish even if there is nothing new
    PublishEvents();
}

void Engine::Impl::ImportFile(const SourceToken& source, const std::string& path)
{
    const auto& parser = eventPool.GetParser(source);

    std::ifstream file{path, std::ios::binary};
    if (!file)
        throw std::runtime_error("Cannot open the file");

    std::size_t lineNumber       = 0;
    std::size_t importedLines    = 0;
    std::size_t skippedLines     = 0;
    std::size_t firstSkippedLine = 0;

    auto expander = eventPool.GetExpander();
    for (std::string line; std::getline(file, line);)
    {
        ++lineNumber;
        if (line.ends_with('\r'))
            line.pop_back();
        if (line.empty())
            continue;

        std::array<std::string_view, tagl_attribute_count> fields{};
        bool accepted = false;
        try
        {
            accepted = parser(line, fields);
        }
        catch (const std::exception& e)
        {
            // Keep the events that precede this line
            logger.Error(F_("The parser failed at line {} of '{}': {}", lineNumber, path, e.what()));
            break;
        }

        if (!accepted || !expander.Add(source, fields))
        {
            if (++skippedLines == 1)
                firstSkippedLine = lineNumber;
            continue;
        }

        ++importedLines;
        if (expander.Size() >= MergeThreshold)
        {
            eventPool.Merge(std::move(expander));
            expander = eventPool.GetExpander();
        }
    }
    eventPool.Merge(std::move(expander));

    if (file.bad())
        logger.Error(F_("Failed to read '{}' after line {}", path, lineNumber));
    if (skippedLines != 0)
        logger.Warning(F_("Skipped {} invalid lines of '{}', the first one is line {}", skippedLines, path, firstSkippedLine));
    logger.Info(F_("Imported {} events from '{}'", importedLines, path));
}

void Engine::Impl::PublishEvents()
{
    const auto publication = eventPool.Publish();
    if (!onPublish)
        return;

    try
    {
        onPublish(publication);
    }
    catch (const std::exception& e)
    {
        logger.Error(F_("The publish callback failed: {}", e.what()));
    }
}
    
} // namespace tagl
