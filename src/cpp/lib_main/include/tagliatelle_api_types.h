#ifndef TAGLIATELLE_API_TYPES_H
#define TAGLIATELLE_API_TYPES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// UTF-8 string
typedef struct {
    const char* str;
    uint64_t    len; // In bytes
} tagl_utf8_string_view;

#ifdef __cplusplus
typedef char16_t tagl_char16;
#else
typedef uint16_t tagl_char16;
#endif

// UTF-16 string
typedef struct {
    const tagl_char16* str;
    uint64_t           len; // In code units, not in bytes
} tagl_utf16_string_view;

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
