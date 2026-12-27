#pragma once

#include "Utils.hpp"
#include "tagliatelle_api_types.h"

#include <cstdint>

namespace tagl
{
    
    enum class AttributeKind
    {
        Timestamp,
        Text,
        DynamicEnum,
        StaticEnum,
        Number
    };

    template<class T>
    concept EventAttribute = requires ()
    {
        typename std::integral_constant<AttributeKind, T::Kind>;
        typename std::bool_constant<T::IsTiebraker>;
    };

    template<class T>
    concept TiebrakerAttribute = requires ()
    {
        requires EventAttribute<T>;
        requires T::IsTiebraker;
        typename std::integral_constant<std::size_t, T::TiebrakerRank>;
    };

    #define NOT_TIEBRAKER inline static constexpr bool IsTiebraker = false

    #define TIEBRAKER(rank)                                       \
        inline static constexpr bool        IsTiebraker   = true; \
        inline static constexpr std::size_t TiebrakerRank = rank


///////////////////////////////////////////////////////////////////////////
// TextAttribute

    enum class LongTextHandlingStrategy
    {
        Truncate,
        Keep
    };

    template<class T>
    concept TextAttribute = requires()
    {
        requires EventAttribute<T>;
        requires T::Kind == AttributeKind::Text;
        typename std::integral_constant<std::size_t, T::PageSize>;
        typename std::integral_constant<std::size_t, T::MaxLength>;
        typename std::integral_constant<LongTextHandlingStrategy, T::LongTextHandling>;
        requires T::PageSize >= T::MaxLength;
        requires T::MaxLength > 0;
    };

    #define DEFINE_TEXT_PART(name, maxLen, pageSize, longTextHandling)                  \
        class name final { public:                                                      \
            NOT_TIEBRAKER;                                                              \
            inline static constexpr AttributeKind Kind = AttributeKind::Text;           \
            inline static constexpr std::size_t MaxLength = maxLen;                     \
            inline static constexpr std::size_t PageSize  = pageSize;                   \
            inline static constexpr LongTextHandlingStrategy LongTextHandling = LongTextHandlingStrategy:: longTextHandling; \
        }; \
        static_assert(tagl::TextAttribute<name>)

///////////////////////////////////////////////////////////////////////////
// StaticEnumAttribute

    template<class T>
    concept StaticEnumAttribute = requires()
    {
        requires EventAttribute<T>;
        requires T::Kind == AttributeKind::StaticEnum;
        requires _detail::AreUnique(T::Values);
    };

    #define DEFINE_STATIC_ENUM_PART(name, values)                                           \
        class name final { public:                                                          \
            NOT_TIEBRAKER;                                                                  \
            inline static constexpr AttributeKind Kind = AttributeKind::StaticEnum;         \
            inline static constexpr auto Values = _detail::SortStrings values ;             \
        }; \
        static_assert(tagl::StaticEnumAttribute<name>)

///////////////////////////////////////////////////////////////////////////
// NumberAttribute

    template<class T>
    concept NumberAttribute = requires()
    {
        requires EventAttribute<T>;
        requires T::Kind == AttributeKind::Number;
        requires std::is_arithmetic_v<typename T::Representation>;
    };

    #define DEFINE_NUMBER_PART(name, representation, tiebraker)                         \
        class name final { public:                                                      \
            tiebraker;                                                                  \
            inline static constexpr AttributeKind Kind = AttributeKind::Number;         \
            using Representation = representation;                                      \
        }; \
        static_assert(tagl::NumberAttribute<name>)

///////////////////////////////////////////////////////////////////////////
// TimestampAttribute

    template<class T>
    concept TimestampAttribute = requires()
    {
        requires TiebrakerAttribute<T>;
        requires T::Kind == AttributeKind::Timestamp;
    };

    #define DEFINE_TIMESTAMP_PART(name, tiebrakerRank)                                      \
        class name final { public:                                                          \
            TIEBRAKER(tiebrakerRank);                                                       \
            inline static constexpr AttributeKind Kind = AttributeKind::Timestamp;          \
        }; \
        static_assert(tagl::EventAttribute<name>); \
        static_assert(tagl::TimestampAttribute<name>)

///////////////////////////////////////////////////////////////////////////
// DynamicEnumAttribute

    template<class T>
    concept DynamicEnumAttribute = requires()
    {
        requires EventAttribute<T>;
        requires T::Kind == AttributeKind::DynamicEnum;
        typename std::integral_constant<std::size_t, T::PageSize>;
        typename std::integral_constant<std::size_t, T::MaxLength>;
        typename std::integral_constant<LongTextHandlingStrategy, T::LongTextHandling>;
        requires T::PageSize >= T::MaxLength;
        requires T::MaxLength > 0;
    };

    #define DEFINE_DYNAMIC_ENUM_PART(name, maxLen, pageSize, longTextHandling)                  \
        class name final { public:                                                              \
            NOT_TIEBRAKER;                                                                      \
            inline static constexpr AttributeKind Kind = AttributeKind::DynamicEnum;            \
            inline static constexpr std::size_t MaxLength = maxLen;                             \
            inline static constexpr std::size_t PageSize  = pageSize;                           \
            inline static constexpr LongTextHandlingStrategy LongTextHandling = LongTextHandlingStrategy:: longTextHandling; \
        }; \
        static_assert(tagl::DynamicEnumAttribute<name>)

///////////////////////////////////////////////////////////////////////////
// EventDefinition

    namespace _detail
    {

        template<class...Attributes>
        constexpr std::size_t TimestampCount = ((TimestampAttribute<Attributes> ? 1 : 0) + ...);

        template<class...Attributes>
        constexpr std::size_t TiebrakerCount = ((TiebrakerAttribute<Attributes> ? 1 : 0) + ...);
        
        template<class...Attributes>
        consteval std::size_t NthTiebrakerRank(const std::size_t n)
        {
            std::size_t rank;
            bool found = false;
            auto Check = [&, num = 0]<class P>()mutable
            {
                if constexpr(TiebrakerAttribute<P>)
                {
                    if (n == num)
                    {
                        rank  = P::TiebrakerRank;
                        found = true;
                    }
                    ++num;
                }
            };

            (Check.template operator()<Attributes>(), ...);
            if (!found) throw;
            return rank;
        }
        
        template<class...Attributes>
        consteval bool UnambiguousTiebrakers()
        {
            std::array<std::size_t, TiebrakerCount<Attributes...>> arr;
            for (int i = 0; i < arr.size(); ++i)
            {
                arr[i] = NthTiebrakerRank<Attributes...>(i);
            }
            std::ranges::sort(arr);
            return std::adjacent_find(arr.cbegin(), arr.cend(), [](const auto a, const auto b){ return a == b; }) == arr.cend();
        }

    } // namespace _detail

    template<class...Attributes>
    concept EventDefinition = requires
    {
        requires (EventAttribute<Attributes> && ...);
        requires _detail::UniqueTypes<Attributes...>();
        requires _detail::TimestampCount<Attributes...> == 1;
        requires _detail::UnambiguousTiebrakers<Attributes...>();
    };

    // Holds the attributes of an event class, so that they can be referred to as a single type
    template<class...Attributes>
    struct EventClass {};

} // namespace tagl
