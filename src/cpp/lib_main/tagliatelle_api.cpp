#include "tagliatelle_api.h"

#include <algorithm>
#include <array>
#include <exception>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

#include "Engine.hpp"
#include "EventPool.hpp"
#include "FormatUtils.hpp"
#include "LoggingEndpoint.hpp"

struct tagl_engine
{
    tagl::logging::Endpoint       logger;
    std::unique_ptr<tagl::Engine> engine; // Uses the logger, so it must be the last one
};

namespace
{

    using tagl::logging::Level;

    static_assert(std::to_underlying(Level::Debug)   == tagl_log_debug);
    static_assert(std::to_underlying(Level::Info)    == tagl_log_info);
    static_assert(std::to_underlying(Level::Warning) == tagl_log_warning);
    static_assert(std::to_underlying(Level::Error)   == tagl_log_error);
    static_assert(std::to_underlying(Level::Fatal)   == tagl_log_fatal);

    tagl_utf8_string_view ToC  (const std::string_view str) { return { .str = str.data(), .len = str.size() }; }
    std::string_view ToCpp(const tagl_utf8_string_view str) { return { str.str, str.len }; }

    tagl_utf16_string_view ToC(const std::u16string_view str) { return { .str = str.data(), .len = str.size() }; }

    tagl::logging::Endpoint MakeLogger(const tagl_engine_args& args)
    {
        return {[onLog = args.on_log, userData = args.user_data](const Level level, const auto& getMessage)
        {
            if (onLog)
                onLog(userData, static_cast<tagl_log_level>(level), ToC(getMessage()));
        }};
    }

    tagl::EventParser MakeParser(const tagl_parse_callback parser, void* const userData)
    {
        return [=](const std::string_view line, const std::span<std::string_view> fields)
        {
            std::array<tagl_utf8_string_view, tagl_attribute_count> parsed{};
            if (!parser(userData, ToC(line), parsed.data()))
                return false;
            std::ranges::transform(parsed, fields.begin(), ToCpp);
            return true;
        };
    }

    // Exceptions must not leave the library: logs them, and returns the given value instead
    template<class Result>
    Result Guarded(tagl::logging::Endpoint& logger, const std::string_view function, Result onError, auto&& op) noexcept
    {
        try
        {
            return op();
        }
        catch (const std::exception& e)
        {
            logger.Error(F_("{} failed: {}", function, e.what()));
        }
        return onError;
    }

} // namespace

extern "C"
{

tagl_engine* tagl_engine_create(const tagl_engine_args* const args)
{
    if (!args)
        return nullptr;

    auto logger = MakeLogger(*args);
    return Guarded<tagl_engine*>(logger, __func__, nullptr, [&]() -> tagl_engine*
    {
        auto handle = std::make_unique<tagl_engine>(MakeLogger(*args), nullptr);

        tagl::EngineArgs engineArgs{ .logger = handle->logger };
        if (args->on_publish)
        {
            engineArgs.onPublish = [onPublish = args->on_publish, userData = args->user_data](const tagl::Publication& publication)
            {
                onPublish(userData, { .generation = publication.generation, .event_count = publication.eventCount });
            };
        }

        auto engine = tagl::Engine::CreateAndRun(engineArgs);
        if (!engine)
        {
            logger.Error(engine.error());
            return nullptr;
        }
        handle->engine = std::move(*engine);
        return handle.release();
    });
}

void tagl_engine_destroy(tagl_engine* const engine)
{
    delete engine;
}

bool tagl_register_event_source(tagl_engine* const engine, const tagl_utf8_string_view info,
                                const tagl_parse_callback parser, void* const user_data,
                                uint64_t* const source_id)
{
    return Guarded(engine->logger, __func__, false, [&]
    {
        if (!parser || !source_id)
            throw std::invalid_argument("Missing argument");
        const auto token = engine->engine->RegisterEventSource(ToCpp(info), MakeParser(parser, user_data));
        *source_id = tagl::SourceTokenAccess::GetID(token);
        return true;
    });
}

bool tagl_import_files(tagl_engine* const engine, const uint64_t source_id,
                       const char* const* const paths, const uint64_t path_count)
{
    return Guarded(engine->logger, __func__, false, [&]
    {
        engine->engine->PushMessage(tagl::commands::ImportEventsFromFiles{
            .source    = tagl::SourceTokenAccess::Create(source_id),
            .filePaths = std::unordered_set<std::string>(paths, paths + path_count)
        });
        return true;
    });
}

uint64_t tagl_get_batch_size(void)
{
    return tagl::EventBatchSize;
}

tagl_event_batch tagl_get_batch(const tagl_engine* const engine, const uint64_t batch_index)
{
    const auto batch = engine->engine->GetBatch(batch_index);
    return { .generation = batch.generation, .events = batch.events.data(), .event_count = batch.events.size() };
}

tagl_utf16_string_view tagl_decode_enum(const tagl_engine* const engine, const tagl_attribute attribute, const uint64_t encoded)
{
    return ToC(engine->engine->DecodeEnum(attribute, encoded));
}

const char* tagl_get_version(void)
{
    return "1.0.0";
}

} // extern "C"
