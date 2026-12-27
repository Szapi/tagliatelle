#pragma once

#include "EventAttributes.hpp"

namespace tagl::test_event_class
{

// The limits are in bytes of UTF-16
DEFINE_DYNAMIC_ENUM_PART(Host, 8u, 64u, Truncate);

DEFINE_TIMESTAMP_PART(Time, 0);

DEFINE_STATIC_ENUM_PART(Level, ("Low", "Medium", "High"));

DEFINE_NUMBER_PART(Line, std::int32_t, NOT_TIEBRAKER);
DEFINE_NUMBER_PART(Ratio, double, NOT_TIEBRAKER);

DEFINE_DYNAMIC_ENUM_PART(Tag, 4u, 64u, Keep);

DEFINE_TEXT_PART(Text, 16u, 64u, Keep);

} // namespace tagl::test_event_class

#define TAGLIATELLE_EVENT_CLASS \
    tagl::test_event_class::Host, \
    tagl::test_event_class::Time, \
    tagl::test_event_class::Level, \
    tagl::test_event_class::Line, \
    tagl::test_event_class::Ratio, \
    tagl::test_event_class::Tag, \
    tagl::test_event_class::Text
