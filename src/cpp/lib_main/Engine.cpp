#include "Engine.hpp"

#include <atomic>
#include <queue>
#include <thread>

#include "EventPool.hpp"
#include "MutexGuarded.hpp"
#include "Utils.hpp"

namespace tagl
{

struct Engine::Impl
{
    Impl(const EngineArgs&);
    ~Impl();
    IMMOVABLE(Impl);

    void PushMessage(Message message);
    void PopAndHandleMessage();

    logging::Endpoint& logger;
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

///////////////////////////////////////////////////////////////////////////
// Engine::Impl

Engine::Impl::Impl(const EngineArgs& args) : logger{args.logger}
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

    // TODO handle commands
}
    
} // namespace tagl
