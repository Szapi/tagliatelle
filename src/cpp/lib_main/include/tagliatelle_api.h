#ifndef TAGLIATELLE_API_H
#define TAGLIATELLE_API_H

/*
 * The C API is the only public interface of the library.
 *
 * - The texts of events are UTF-16, all other strings are UTF-8.
 * - String views are not null-terminated, and can be NULL if they are empty.
 * - Functions can be called from any thread, unless noted otherwise.
 * - Functions that can fail log the reason of the failure.
 * - Callbacks must not throw exceptions, and must not destroy the engine.
 */

#include <stdbool.h>
#include <stdint.h>

#include "ExportDefs.h"
#include "ReflectedApiTypes.h" /* Generated from the event class definition */
#include "tagliatelle_api_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------- */
/* Engine                                                           */

typedef struct tagl_engine tagl_engine;

/* Can be called from any thread, even concurrently. The message is only valid during the call. */
typedef void (*tagl_log_callback)(void* user_data, tagl_log_level level, tagl_utf8_string_view message);

/*
 * Tells that there are new events to request. There is one publication for each import, even if it fails.
 * Called on the thread of the engine, so it should only notify the consumers of the events.
 */
typedef void (*tagl_publish_callback)(void* user_data, tagl_publication publication);

typedef struct {
    void*                 user_data;  /* Passed to the callbacks below */
    tagl_log_callback     on_log;     /* Can be NULL */
    tagl_publish_callback on_publish; /* Can be NULL */
} tagl_engine_args;

/* Creates and runs an engine. Returns NULL on failure. */
TAGLIATELLE_API tagl_engine* tagl_engine_create(const tagl_engine_args* args);

/*
 * Completes the pending imports, then destroys the engine. Callbacks can be called until this returns.
 * Invalidates everything that was obtained from the engine. Does nothing if the engine is NULL.
 */
TAGLIATELLE_API void tagl_engine_destroy(tagl_engine* engine);

/* ---------------------------------------------------------------- */
/* Import                                                           */

/*
 * Splits a line of input into the text of the event attributes. Returns false to skip the line.
 *
 * Fields are indexed by tagl_attribute, and are initially empty. They are copied after the callback returns,
 * so they should refer to the line or to static text. Invalid UTF-8 sequences are replaced by U+FFFD.
 * Format of timestamps: YYYY-MM-DD hh:mm:ss[.fraction], in UTC.
 *
 * Called on the thread of the engine.
 */
typedef bool (*tagl_parse_callback)(void* user_data, tagl_utf8_string_view line, tagl_utf8_string_view fields[tagl_attribute_count]);

/*
 * Registers a source of events with its parser. The user data is passed to the parser.
 * Events have the resulting ID in their metadata. Returns false on failure.
 */
TAGLIATELLE_API bool tagl_register_event_source(tagl_engine* engine, tagl_utf8_string_view info,
                                                tagl_parse_callback parser, void* user_data,
                                                uint64_t* source_id);

/*
 * Starts to import text files, using the parser of the given event source.
 * The result is reported by the publish callback. Returns false if the import could not be started.
 */
TAGLIATELLE_API bool tagl_import_files(tagl_engine* engine, uint64_t source_id,
                                       const char* const* paths, uint64_t path_count);

/* ---------------------------------------------------------------- */
/* Events                                                           */

/* A zero-copy view of published events, which remains valid until the engine is destroyed */
typedef struct {
    uint64_t                    generation; /* The latest publication at the time of the request */
    const tagl_encoded_event_t* events;
    uint64_t                    event_count;
} tagl_event_batch;

/* Number of events in a full batch */
TAGLIATELLE_API uint64_t tagl_get_batch_size(void);

/*
 * Batch N contains the published events from index N * batch size.
 * Returns no events if the index is out of range.
 */
TAGLIATELLE_API tagl_event_batch tagl_get_batch(const tagl_engine* engine, uint64_t batch_index);

/* Returns the text of a static or dynamic enum attribute, which remains valid until the engine is destroyed */
TAGLIATELLE_API tagl_utf16_string_view tagl_decode_enum(const tagl_engine* engine, tagl_attribute attribute, uint64_t encoded);

/* ---------------------------------------------------------------- */

/* Returns a null-terminated string */
TAGLIATELLE_API const char* tagl_get_version(void);

#ifdef __cplusplus
} // extern "C"
#endif

#endif
