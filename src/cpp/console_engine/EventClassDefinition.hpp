#pragma once

#include "EventAttributes.hpp"

namespace tagliatelle::event_class
{

DEFINE_TIMESTAMP_PART(TimeStamp, 0);

DEFINE_STATIC_ENUM_PART(Severity, ("Debug", "Call", "Verbose", "Info", "Warning", "Error", "Fatal"));

DEFINE_DYNAMIC_ENUM_PART(Host, 32u, 1024u, Truncate);

DEFINE_DYNAMIC_ENUM_PART(Executable, 32u, 1024u, Truncate);

DEFINE_NUMBER_PART(ProcessID, std::uint32_t, NOT_TIEBRAKER);
DEFINE_NUMBER_PART(ThreadID, std::uint32_t, NOT_TIEBRAKER);

DEFINE_TEXT_PART(Message, 256, 1024u * 1024u, Keep);

} // namespace tagliatelle

#define TAGLIATELLE_EVENT_CLASS \
    tagliatelle::event_class::TimeStamp, \
    tagliatelle::event_class::Severity, \
    tagliatelle::event_class::ProcessID, \
    tagliatelle::event_class::ThreadID, \
    tagliatelle::event_class::Message, \
    tagliatelle::event_class::Host, \
    tagliatelle::event_class::Executable
