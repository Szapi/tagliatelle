#pragma once

#ifndef TAGLIATELLE_EVENT_CLASS_HEADER
static_assert(false, "Compiling without event class definition!");
#else
#include TAGLIATELLE_EVENT_CLASS_HEADER

#include "EventAttributes.hpp"

static_assert(tagl::EventDefinition< TAGLIATELLE_EVENT_CLASS >, "Invalid event class definition");

namespace tagl
{

    // The event class that this library is built with
    using ConfiguredEventClass = EventClass< TAGLIATELLE_EVENT_CLASS >;

} // namespace tagl

#endif
