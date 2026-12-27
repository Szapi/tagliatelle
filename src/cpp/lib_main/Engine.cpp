#include "Engine.hpp"

#include <array>
#include <exception>
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>

#include "FormatUtils.hpp"
#include "Unicode.hpp"
#include "Utils.hpp"

namespace tagl
{

namespace
{
    // Import merges the new events in chunks of this size, so that readers are never locked out for long
    constexpr std::size_t MergeThreshold = 64u * EventBatchSize;
}

std::expected<std::unique_ptr<Engine>, std::string> Engine::CreateAndRun(const EngineArgs& args)
{
    return std::make_unique<Engine>(args);
}

Engine::Engine(const EngineArgs& args) : logger{args.logger}, onPublish{args.onPublish}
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

Engine::~Engine()
{
    PushMessage(tagl::commands::Shutdown{});
    mainMessageThread->join();
    mainMessageThread.reset();
    logger.Info("Engine destroyed");
}

void Engine::PushMessage(Message message)
{
    messageQueue([&](std::queue<Message>& queue)
    {
        queue.emplace(std::move(message));
        pendingMessage.test_and_set();
    });
    pendingMessage.notify_one();
}

SourceToken Engine::RegisterEventSource(const std::string_view info, EventParser parser)
{
    return eventPool.RegisterEventSource(info, std::move(parser));
}

EventBatch Engine::GetBatch(const std::size_t batchIndex) const
{
    return eventPool.GetBatch(batchIndex);
}

std::u16string_view Engine::DecodeEnum(const tagl_attribute attribute, const std::uint64_t encoded) const
{
    return eventPool.DecodeEnum(attribute, encoded);
}

void Engine::PopAndHandleMessage()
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

void Engine::ImportEvents(const commands::ImportEventsFromFiles& command)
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

void Engine::ImportFile(const SourceToken& source, const std::string& path)
{
    const auto& parser = eventPool.GetParser(source);

    const std::filesystem::path utf8Path{std::u8string(path.begin(), path.end())};
    std::ifstream file{utf8Path, std::ios::binary};
    if (!file)
        throw std::runtime_error("Cannot open the file");

    std::size_t lineNumber        = 0;
    std::size_t importedLines     = 0;
    std::size_t skippedLines      = 0;
    std::size_t firstSkippedLine  = 0;
    std::size_t repairedLines     = 0;
    std::size_t firstRepairedLine = 0;

    std::array<std::string, tagl_attribute_count> repairedFields; // Only to reuse their memory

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

        bool repaired = false;
        for (std::size_t i = 0; accepted && i < fields.size(); ++i)
            repaired |= ReplaceInvalidUtf8(fields[i], repairedFields[i]);

        if (!accepted || !expander.Add(source, fields))
        {
            if (++skippedLines == 1)
                firstSkippedLine = lineNumber;
            continue;
        }

        ++importedLines;
        if (repaired && ++repairedLines == 1)
            firstRepairedLine = lineNumber;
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
    if (repairedLines != 0)
        logger.Warning(F_("Replaced invalid UTF-8 in {} lines of '{}', the first one is line {}", repairedLines, path, firstRepairedLine));
    logger.Info(F_("Imported {} events from '{}'", importedLines, path));
}

void Engine::PublishEvents()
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
