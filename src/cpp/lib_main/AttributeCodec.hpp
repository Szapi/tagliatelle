#pragma once

#include <chrono>
#include <string>
#include <vector>

#include "EventAttributes.hpp"
#include "StableTextBuffer.hpp"
#include "TrivialTextStorage.hpp"
#include "SizeSensitiveTextStorage.hpp"
#include "TruncatingTextStorage.hpp"
#include "WordDictionary.hpp"

namespace tagliatelle
{

    // TODO: Make these descriptions more precise...
    // Summary: The Codec<T> classes encode the different parts (attributes) of the event as POD
    //          (trivial) types for efficient storage and filtering.
    // Contract: Decoding events (for the UI or filtering) can be done without mutex locking,
    //           even while the codec is being used for encoding newly acquired events.
    // Contract: UI receives decoded events as a set of string_view's, in a zero-copy fashion,
    //           which must remain valid until program end or a full clear.
    template<class> class Codec {};

///////////////////////////////////////////////////////////////////////////
// TextAttribute

    template<class T> requires TextAttribute<T>
    class Codec<T>
    {
    public:
        using EncodedType = tagl_string_view;

        [[nodiscard]] auto Encode(const auto& str) -> EncodedType
        {
            std::string_view cpp_view = storage.Store(str);
            return tagl_string_view{ .str = const_cast<char*>(cpp_view.data()), .len = cpp_view.length() };
        }

        [[nodiscard]] auto Decode(const EncodedType e) const -> std::string_view
        {
            return std::string_view{ e.str, e.len };
        }

    private:
        // Stable text buffers allow simultaneous encoding/decoding
        std::conditional_t<
            T::LongTextHandling == LongTextHandlingStrategy::Keep,
            SizeSensitiveTextStorage<T::MaxLength, T::PageSize>,
            TruncatingTextStorage<T::MaxLength, T::PageSize>
        > storage;
    };
    
///////////////////////////////////////////////////////////////////////////
// StaticEnumAttribute
    
    template<class T> requires StaticEnumAttribute<T>
    class Codec<T>
    {
    public:
        using EncodedType = uint64_t;

        // Technically a compile-time construct, so parallel encoding/decoding is safe.
        // Nice-to-have in the future: Perfect hashing (e.g. gperf)
        [[nodiscard]] constexpr auto Encode(const std::string_view str) -> EncodedType
        {
            static_assert(std::ranges::is_sorted(T::Values));
            const auto it = std::ranges::lower_bound(T::Values, str);
            // Note: operator== comparison of string_views could be omitted for performance --> new parameter for attribute
            if (it != T::Values.cend() && *it == str) [[likely]]
                return static_cast<EncodedType>(std::distance(T::Values.cbegin(), it));

            return T::Values.size();
        }

        [[nodiscard]] constexpr auto Decode(const EncodedType n) const -> std::string_view
        {
            if (n >= T::Values.size()) [[unlikely]]
                return "!INVALID ENUM!";

            return T::Values[n];
        }
    };
    
///////////////////////////////////////////////////////////////////////////
// TimestampAttribute

    using TimestampType = std::chrono::system_clock::time_point;

    template<class T> requires TimestampAttribute<T>
    class Codec<T>
    {
        static_assert(std::is_same_v<TimestampType::rep, int64_t>);
    public:
        using EncodedType = int64_t;

        [[nodiscard]] constexpr auto Encode(const TimestampType ts) -> EncodedType
        {
            return ts.time_since_epoch().count();
        }

        [[nodiscard]] constexpr auto Decode(const EncodedType e) const -> TimestampType
        {
            return TimestampType{ TimestampType::duration{ e } };
        }
    };
    
///////////////////////////////////////////////////////////////////////////
// DynamicEnumAttribute

    template<class T> requires DynamicEnumAttribute<T>
    class Codec<T>
    {
    public:
        using EncodedType = uint64_t;

        [[nodiscard]] auto Encode(const std::string_view str) -> EncodedType
        {
            if constexpr (T::LongTextHandling == LongTextHandlingStrategy::Truncate)
            {
                if (str.length() > T::MaxLength)
                {
                    return Encode(
                        std::string_view{str.data(), T::MaxLength}
                    );
                }
            }

            return dictionary.Encode(str);
        }

        [[nodiscard]] auto Decode(const EncodedType n) const -> std::string_view
        {
            dictionary.Decode(n);
        }
    
    private:
        using TextStorageT = std::conditional_t<
            T::LongTextHandling == LongTextHandlingStrategy::Keep,
            SizeSensitiveTextStorage<T::MaxLength, T::PageSize>,
            TruncatingTextStorage<T::MaxLength, T::PageSize>
        >;

        TextStorageT textStorage;
        WordDictionary<EncodedType, decltype(textStorage.GetInterface())> dictionary{ textStorage.GetInterface() };
    };
    
///////////////////////////////////////////////////////////////////////////
// NumberAttribute

    template<class T> requires NumberAttribute<T>
    class Codec<T>
    {
    public:
        using RawType     = typename T::Representation;
        using EncodedType = RawType;

        [[nodiscard]] constexpr auto Encode(const RawType r) -> EncodedType
        {
            return r;
        }

        [[nodiscard]] constexpr auto Decode(const EncodedType e) const -> RawType
        {
            return e;
        }
    };

} // namespace tagliatelle
