#ifndef TAGLIATELLE_API_TYPES_H
#define TAGLIATELLE_API_TYPES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char* str;
    uint64_t    len;
} tagl_string_view;

typedef struct {
    uint64_t uniqueID;
    uint64_t sourceID;
} tagl_event_metadata;

typedef enum {
    tagl_log_debug,
    tagl_log_info,
    tagl_log_warning,
    tagl_log_error,
    tagl_log_fatal
} tagl_log_level;

typedef struct {
    uint64_t generation;  // Increases with each publication
    uint64_t event_count; // Total number of published events
} tagl_publication;

#ifdef __cplusplus
} // extern "C"
#endif

#endif
