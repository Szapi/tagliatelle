#include "_EventClassDefinitionInclude.hpp"
#include "AttributeCodec.hpp"
#include "Reflection.hpp"

#include <algorithm>
#include <format>
#include <iostream>
#include <ranges>

static_assert(tagl::EventDefinition< TAGLIATELLE_EVENT_CLASS >);

consteval auto UnqualifiedName(const std::meta::info x) -> std::string_view
{
    std::string_view name = std::meta::display_string_of(x);
    name.remove_prefix(name.rfind(':') + 1u);
    return name;
}

template<class... Attr>
consteval auto DefineEncodedEvent() -> std::string_view
{
    namespace r = std::ranges;
    namespace v = std::views;
    namespace m = std::meta;
    using namespace std::string_view_literals;

    auto encodingOf = [](m::info attr) -> m::info
    {
        m::info codec    = m::substitute(^^tagl::Codec, { attr });
        m::info encoding = tagl::MemberByName(codec, "EncodedType");
        if (!m::is_type_alias(encoding))
            throw m::exception("Codec should have an 'EncodedType' member typedef", codec);
        return m::dealias(encoding);
    };

    const std::vector attributes  = {^^Attr...};

    auto types = v::concat(
        v::single("tagl_event_metadata"sv),
        attributes | v::transform(encodingOf) | v::transform(m::display_string_of)
    );
    const std::size_t longestType = r::max(types | v::transform(&std::string_view::size));
                                       
    auto names = v::concat(v::single("0_tagl_metadata"sv), attributes | v::transform(UnqualifiedName));
    
    std::string declarations;
    for (auto [type, name] : v::zip(types, names))
    {
        auto line = std::string(longestType, ' ') + " m_" + name + ";\n";
        r::copy(type, line.begin());
        declarations.append(4, ' ').append(line);
    }
    return std::define_static_string("typedef struct {\n" + declarations + "} tagl_encoded_event_t;");
}

// The position of each attribute in the event class
template<class... Attr>
consteval auto DefineAttributeEnum() -> std::string_view
{
    std::string enumerators;
    for (const auto attr : {^^Attr...})
        enumerators.append("    tagl_attribute_").append(UnqualifiedName(attr)).append(",\n");
    return std::define_static_string("typedef enum {\n" + enumerators + "    tagl_attribute_count\n} tagl_attribute;");
}

//--------------------------------------------------------------------

constexpr auto headerTpl = R"(#ifndef TAGLIATELLE_REFLECTED_API_TYPES_H
#define TAGLIATELLE_REFLECTED_API_TYPES_H

#include "tagliatelle_api_types.h"

#ifdef __cplusplus
extern "C" {{
#endif

{}

{}

#ifdef __cplusplus
}} // extern "C"
#endif

#endif)";

int main() {
    std::cout << std::format(
        headerTpl,
        DefineAttributeEnum<TAGLIATELLE_EVENT_CLASS>(),
        DefineEncodedEvent<TAGLIATELLE_EVENT_CLASS>()
    );
}
