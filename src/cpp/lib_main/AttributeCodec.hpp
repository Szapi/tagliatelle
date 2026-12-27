#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "EventAttributes.hpp"
#include "StableTextBuffer.hpp"
#include "SizeSensitiveTextStorage.hpp"
#include "Unicode.hpp"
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
    // Contract: Texts are encoded from valid UTF-8, and decoded to UTF-16.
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

    // Stores the texts of an attribute as UTF-16, and applies its size limit.
    // Stable text buffers allow storing new texts while others are being read.
    template<HasTextStorageParameters T>
    class Utf16TextStorage
    {
        inline static constexpr bool CanTruncate = T::LongTextHandling == LongTextHandlingStrategy::Truncate;

    public:
        [[nodiscard]] auto Store(const std::string_view utf8) -> std::u16string_view
        {
            return storage.Store(Convert(utf8));
        }

        // Returns the part of the text that Store() would keep
        [[nodiscard]] auto ApplyLimit(const std::string_view utf8) -> std::string_view
        {
            // UTF-16 never needs more code units than UTF-8
            if (!CanTruncate || utf8.size() * sizeof(char16_t) <= T::MaxBytes)
                return utf8;

            return utf8.substr(0, Utf8Size(Convert(utf8)));
        }

    private:
        [[nodiscard]] auto Convert(const std::string_view utf8) -> std::u16string_view
        {
            const auto text = ConvertToUtf16(utf8, buffer);
            if constexpr (CanTruncate)
                return truncator.Truncate(text, T::MaxBytes);
            else
                return text;
        }

        std::conditional_t<
            CanTruncate,
            StableTextBuffer<T::PageSize, char16_t>,
            SizeSensitiveTextStorage<T::MaxBytes, T::PageSize, char16_t>
        > storage;

        std::conditional_t<CanTruncate, GraphemeTruncator, std::monostate> truncator;
        std::u16string buffer; // Only to reuse its memory
    };

///////////////////////////////////////////////////////////////////////////
// TextAttribute

    template<class T> requires TextAttribute<T>
    class Codec<T> : public DirectlyExpandable<Codec<T>>
    {
    public:
        using EncodedType = tagl_utf16_string_view;

        [[nodiscard]] auto Encode(const std::string_view str) -> EncodedType
        {
            const auto stored = texts.Store(str);
            return { .str = stored.data(), .len = stored.length() };
        }

        [[nodiscard]] auto Decode(const EncodedType e) const -> std::u16string_view
        {
            return { e.str, e.len };
        }

    private:
        Utf16TextStorage<T> texts;
    };
    
///////////////////////////////////////////////////////////////////////////
// StaticEnumAttribute
    
    template<class T> requires StaticEnumAttribute<T>
    class Codec<T> : public DirectlyExpandable<Codec<T>>
    {
    public:
        using EncodedType = uint64_t;

        // Changes nothing, so parallel encoding/decoding is safe.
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

        // The result is valid as long as the codec exists
        [[nodiscard]] auto Decode(const EncodedType n) const -> std::u16string_view
        {
            if (n >= texts.size()) [[unlikely]]
                return u"!INVALID ENUM!";

            return texts[n];
        }

    private:
        using Texts = std::array<std::u16string, T::Values.size()>;

        const Texts texts = []
        {
            Texts converted;
            for (std::size_t i = 0; i < converted.size(); ++i)
                (void)ConvertToUtf16(T::Values[i], converted[i]);
            return converted;
        }();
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
        using KeyStorage = SizeSensitiveTextStorage<T::MaxBytes, T::PageSize>;
        using Dictionary = WordDictionary<uint64_t, typename KeyStorage::StorageInterface>;

    public:
        using EncodedType = uint64_t;

        Codec() = default;
        IMMOVABLE(Codec); // The dictionary refers to the storage of its keys

        class Expander
        {
            friend class Codec;
        public:
            Expander(Codec& codec) : codec{&codec}, words{codec.dictionary.GetExpander()} {}
            MOVE_ONLY(Expander);

            [[nodiscard]] auto Encode(const std::string_view str) -> EncodedType
            {
                const auto word    = codec->texts.ApplyLimit(str);
                const auto encoded = words.Encode(word);
                if (encoded == codec->decodeTable.size() + newTexts.size()) // The dictionary numbers new words consecutively
                    newTexts.push_back(codec->texts.Store(word));
                return encoded;
            }

        private:
            Codec*                           codec;
            typename Dictionary::Expander    words;
            std::vector<std::u16string_view> newTexts;
        };

        [[nodiscard]] Expander GetExpander() { return {*this}; }

        void Merge(Expander&& expander)
        {
            dictionary.Merge(std::move(expander.words));
            decodeTable.append_range(expander.newTexts);
        }

        [[nodiscard]] auto Decode(const EncodedType n) const -> std::u16string_view
        {
            if (n >= decodeTable.size()) [[unlikely]]
                return u"!OUT OF RANGE!";

            return decodeTable[n];
        }
    
    private:
        // Words are looked up as UTF-8, because that is how new events arrive
        KeyStorage keys;
        Dictionary dictionary{ keys.GetInterface() };

        // Indexed by the encoded value, the first item is the empty string (just like in the dictionary)
        Utf16TextStorage<T>              texts;
        std::vector<std::u16string_view> decodeTable{std::u16string_view{}};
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
