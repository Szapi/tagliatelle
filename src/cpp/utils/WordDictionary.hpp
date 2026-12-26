#pragma once

#include <concepts>
#include <limits>
#include <optional>
#include <unordered_map>
#include <vector>

#include "StableTextStorageInterfaceConcept.hpp"
#include "Utils.hpp"
#include "Permit.hpp"

namespace tagl
{

    template<
        std::integral EncodeType,
        concepts::StableTextStorageInterface TextStorage,
        EncodeType MaxValue = std::numeric_limits<EncodeType>::max()
    >
    class WordDictionary
    {
        inline static constexpr EncodeType EmptyEncoded  = 0; // Reserved for empty string
        inline static constexpr EncodeType StartingValue = 1;

        inline static constexpr auto DictionaryFullString = std::string_view{"!DICTIONARY FULL!"};

    public:
        WordDictionary(TextStorage textStorage) : texts{textStorage} {}
        
        // Helper constructor for CTAD
        WordDictionary(_detail::With<EncodeType>,
                       TextStorage textStorage,
                       _detail::Constant<EncodeType, MaxValue>) :
            WordDictionary(textStorage)
        {}

        MOVE_ONLY(WordDictionary);

        EncodeType Encode(const std::string_view str)
        {
            if (const auto known = TryEncode(str); known.has_value()) [[likely]]
                return *known;

            if (MaxValue == nextValue) [[unlikely]]
                return MaxValue;

            // Store can throw, so it must precede any change of the dictionary
            const auto stored = texts.Store(str);
            ASSERT(str == stored && decodeMap.size() == static_cast<std::size_t>(nextValue), "WordDictionary: encoding error");

            const auto encoded = nextValue;
            encodeMap.emplace(stored, encoded);
            decodeMap.emplace_back(stored);
            ++nextValue;
            if (MaxValue == nextValue)
                decodeMap.emplace_back(DictionaryFullString);

            return encoded;
        }

        std::optional<EncodeType> TryEncode(const std::string_view str)
        {
            if (str.empty())
                return EmptyEncoded;

            const auto it = encodeMap.find(str);
            if (it != encodeMap.end())
                return it->second;

            return std::nullopt;
        }

        std::string_view Decode(const EncodeType encoded) const
        {
            if (!_detail::ValidIndexZB(encoded, decodeMap)) [[unlikely]]
                return "!OUT OF RANGE!";

            return decodeMap.at(static_cast<std::size_t>(encoded));
        }


        class Expander
        {
            friend class WordDictionary;
        public:
            Expander(WordDictionary& _master)
                : master{ &_master }
            {
                nextValue = _master.GetNextValue(Permit{ this });
            }

            MOVE_ONLY(Expander);

            EncodeType Encode(const std::string_view str)
            {
                if (const auto attempt = master->TryEncode(str); attempt.has_value())
                    return *attempt;

                if (const auto it = encodeMap.find(str); it != encodeMap.end())
                    return it->second;

                if (MaxValue == nextValue) [[unlikely]]
                    return MaxValue;

                // Store can throw, so it must precede any change of the expander
                const auto stored  = master->GetStorage(Permit{ this }).Store(str);
                const auto encoded = nextValue;
                encodeMap.emplace(stored, encoded);
                ++nextValue;
                return encoded;
            }

        private:
            WordDictionary* master;
            EncodeType      nextValue;
            std::unordered_map<std::string_view, EncodeType> encodeMap;
        };

        Expander GetExpander()
        {
            return { *this };
        }

        bool Merge(Expander&& expander)
        {
            ASSERT(this == expander.master, "Trying to merge foreign dictionary expander");

            if (expander.encodeMap.empty())
                return false;

            ASSERT(decodeMap.size() + expander.encodeMap.size() == expander.nextValue, "Expander item count error");

            // Update nextValue
            nextValue = expander.nextValue;

            // Update decodeMap
            decodeMap.resize(nextValue);
            for (const auto [str, encoded] : expander.encodeMap)
            {
                ASSERT(_detail::ValidIndexZB(encoded, decodeMap) && encoded != MaxValue, "Expander item out of range");
                decodeMap.at(static_cast<std::size_t>(encoded)) = str;
            }
            if (MaxValue == nextValue)
                decodeMap.emplace_back(DictionaryFullString);

            // Merge encode maps
            this->encodeMap.merge(std::move(expander.encodeMap));

            return true;
        }

        TextStorage GetStorage(Permit<Expander>)
        {
            return texts;
        }
        EncodeType  GetNextValue(Permit<Expander>)
        {
            return nextValue;
        }

    private:
        TextStorage texts;
        EncodeType  nextValue = StartingValue;

        std::unordered_map<std::string_view, EncodeType> encodeMap;

        // Indexed by the encoded value, the first item is the reserved empty string
        std::vector<std::string_view> decodeMap{std::string_view{}};
    };

} // namespace tagl
