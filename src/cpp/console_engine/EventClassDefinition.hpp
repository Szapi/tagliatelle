#pragma once

#include "EventAttributes.hpp"

namespace tagl::event_class
{

DEFINE_TIMESTAMP_PART(TimeStamp, 0);

DEFINE_STATIC_ENUM_PART(Severity, ("Debug", "Call", "Verbose", "Info", "Warning", "Error", "Fatal"));

// Text sizes are in bytes of UTF-16, so 256 bytes are needed for 128 ASCII characters
DEFINE_DYNAMIC_ENUM_PART(Host,       2u * 128u, 4096u, Keep);
DEFINE_DYNAMIC_ENUM_PART(Executable, 2u * 128u, 4096u, Keep);

DEFINE_NUMBER_PART(ProcessID, std::uint32_t, NOT_TIEBRAKER);
DEFINE_NUMBER_PART(ThreadID, std::uint32_t, NOT_TIEBRAKER);

DEFINE_TEXT_PART(Message, 2u * 4096u, 1024u * 1024u, Keep);

} // namespace tagl

#define TAGLIATELLE_EVENT_CLASS \
    tagl::event_class::TimeStamp, \
    tagl::event_class::Severity, \
    tagl::event_class::ProcessID, \
    tagl::event_class::ThreadID, \
    tagl::event_class::Message, \
    tagl::event_class::Host, \
    tagl::event_class::Executable
