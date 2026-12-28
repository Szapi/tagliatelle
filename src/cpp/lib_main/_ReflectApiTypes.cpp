#include "_EventClassDefinitionInclude.hpp"
#include "AttributeCodec.hpp"
#include "Reflection.hpp"

#include <algorithm>
#include <format>
#include <iostream>
#include <ranges>

consteval auto UnqualifiedName(const std::meta::info x) -> std::string_view
{
    std::string_view name = std::meta::display_string_of(x);
    name.remove_prefix(name.rfind(':') + 1u);
    return name;
}

template<class... Attr>
consteval auto DefineEncodedEvent(tagl::EventClass<Attr...>) -> std::string_view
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

    auto standardNameOf = [](const m::info type) -> std::string_view
    {
        if (m::is_floating_point_type(type))
            throw m::exception("Floating point encoded types are not yet supported", type);

        if (!m::is_integral_type(type))
            return m::display_string_of(type);

        std::string_view result;
        switch(m::bit_size_of(type))
        {
            case 8:  result = "uint8_t";  break;
            case 16: result = "uint16_t"; break;
            case 32: result = "uint32_t"; break;
            case 64: result = "uint64_t"; break;
            default: throw m::exception("Unsupported integer type", type);
        }
        if (m::is_signed_type(type))
            result.remove_prefix(1);
        return result;
    };

    const std::vector attributes  = {^^Attr...};

    auto types = v::concat(
        v::single("tagl_event_metadata"sv),
        attributes | v::transform(encodingOf) | v::transform(standardNameOf)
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
consteval auto DefineAttributeEnum(tagl::EventClass<Attr...>) -> std::string_view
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
        DefineAttributeEnum(tagl::ConfiguredEventClass{}),
        DefineEncodedEvent(tagl::ConfiguredEventClass{})
    );
}
