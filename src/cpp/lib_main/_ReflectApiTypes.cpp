#include "_EventClassDefinitionInclude.hpp"
#include "AttributeCodec.hpp"
#include "Reflection.hpp"

#include <algorithm>
#include <format>
#include <iostream>
#include <ranges>

static_assert(tagliatelle::EventDefinition< TAGLIATELLE_EVENT_CLASS >);

template<class... Attr>
consteval auto DefineEncodedEvent() -> std::string_view
{
    namespace r = std::ranges;
    namespace v = std::views;
    namespace m = std::meta;
    using namespace std::string_view_literals;

    auto encodingOf = [](m::info attr) -> m::info
    {
        m::info codec    = m::substitute(^^tagliatelle::Codec, { attr });
        m::info encoding = tagliatelle::MemberByName(codec, "EncodedType");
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
                                       
    auto unqualName = [](m::info x) -> std::string_view
    {
        std::string_view name = m::display_string_of(x);
        name.remove_prefix(name.rfind(':') + 1u);
        return name;
    };
    auto names = v::concat(v::single("0_tagl_metadata"sv), attributes | v::transform(unqualName));
    
    std::string declarations;
    for (auto [type, name] : v::zip(types, names))
    {
        auto line = std::string(longestType, ' ') + " m_" + name + ";\n";
        r::copy(type, line.begin());
        declarations.append(4, ' ').append(line);
    }
    return std::define_static_string("typedef struct {\n" + declarations + "} tagl_encoded_event_t;");
}

//--------------------------------------------------------------------

constexpr auto headerTpl = R"(#ifndef TAGLIATELLE_REFLECTED_API_TYPES_H
#define TAGLIATELLE_REFLECTED_API_TYPES_H

#include "tagliatelle_api_types.h"

#ifdef __cplusplus
extern "C" {{
#endif

{}

#ifdef __cplusplus
}} // extern "C"
#endif

#endif)";

int main() {
    std::cout << std::format(headerTpl, DefineEncodedEvent<TAGLIATELLE_EVENT_CLASS>());
}
