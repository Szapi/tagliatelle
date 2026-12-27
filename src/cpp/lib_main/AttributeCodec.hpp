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

namespace tagl
{

    // TODO: Make these descriptions more precise...
    // Summary: The Codec<T> classes encode the different parts (attributes) of the event as POD
    //          (trivial) types for efficient storage and filtering.
    // Contract: Newly acquired events are encoded through an Expander, which does not disturb
    //           decoding (for the UI or filtering), so it needs no locking.
    //           There can be only one Expander at a time.
    // Contract: Merge() makes the results of the Expander available for decoding. It needs an exclusive
    //           lock, and decoding a dynamic enum needs a shared one. Other codecs can be decoded without locking.
    // Contract: UI receives decoded events as a set of string_view's, in a zero-copy fashion,
    //           which must remain valid until program end or a full clear.
    template<class> class Codec {};

    // Expander of the codecs that can encode without disturbing decoding.
    // It uses the codec directly, so there is nothing to merge.
    template<class CodecT>
    class DirectExpander
    {
    public:
        DirectExpander(CodecT& codec) : codec{&codec} {}
        MOVE_ONLY(DirectExpander);

        [[nodiscard]] auto Encode(const auto& value) { return codec->Encode(value); }

    private:
        CodecT* codec;
    };

    template<class CodecT>
    class DirectlyExpandable
    {
    public:
        using Expander = DirectExpander<CodecT>;

        [[nodiscard]] Expander GetExpander() { return {static_cast<CodecT&>(*this)}; }

        void Merge(Expander&&) {}
    };

///////////////////////////////////////////////////////////////////////////
// TextAttribute

    template<class T> requires TextAttribute<T>
    class Codec<T> : public DirectlyExpandable<Codec<T>>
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
    class Codec<T> : public DirectlyExpandable<Codec<T>>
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
    class Codec<T> : public DirectlyExpandable<Codec<T>>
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
        using TextStorageT = std::conditional_t<
            T::LongTextHandling == LongTextHandlingStrategy::Keep,
            SizeSensitiveTextStorage<T::MaxLength, T::PageSize>,
            TruncatingTextStorage<T::MaxLength, T::PageSize>
        >;

        using Dictionary = WordDictionary<uint64_t, typename TextStorageT::StorageInterface>;

    public:
        using EncodedType = uint64_t;

        class Expander
        {
            friend class Codec;
        public:
            Expander(Codec& codec) : words{codec.dictionary.GetExpander()} {}
            MOVE_ONLY(Expander);

            [[nodiscard]] auto Encode(const std::string_view str) -> EncodedType
            {
                return words.Encode(ApplyMaxLength(str));
            }

        private:
            typename Dictionary::Expander words;
        };

        [[nodiscard]] Expander GetExpander() { return {*this}; }

        void Merge(Expander&& expander) { dictionary.Merge(std::move(expander.words)); }

        [[nodiscard]] auto Encode(const std::string_view str) -> EncodedType
        {
            return dictionary.Encode(ApplyMaxLength(str));
        }

        [[nodiscard]] auto Decode(const EncodedType n) const -> std::string_view
        {
            return dictionary.Decode(n);
        }
    
    private:
        [[nodiscard]] static constexpr auto ApplyMaxLength(const std::string_view str) -> std::string_view
        {
            if constexpr (T::LongTextHandling == LongTextHandlingStrategy::Truncate)
                return str.substr(0, T::MaxLength);
            else
                return str;
        }

        TextStorageT textStorage;
        Dictionary   dictionary{ textStorage.GetInterface() };
    };
    
///////////////////////////////////////////////////////////////////////////
// NumberAttribute

    template<class T> requires NumberAttribute<T>
    class Codec<T> : public DirectlyExpandable<Codec<T>>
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

} // namespace tagl
