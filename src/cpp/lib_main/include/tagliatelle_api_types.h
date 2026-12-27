#ifndef TAGLIATELLE_API_TYPES_H
#define TAGLIATELLE_API_TYPES_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char*    str;
    uint64_t len;
} tagl_string_view;

typedef struct {
    uint64_t uniqueID;
    uint64_t sourceID;
} tagl_event_metadata;

#ifdef __cplusplus
} // extern "C"
#endif

#endif
