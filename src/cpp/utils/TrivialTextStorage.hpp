#pragma once

#include <deque>
#include <string>
#include <string_view>

#include "StableTextStorageInterfaceConcept.hpp"
#include "Utils.hpp"

namespace tagl
{

    template<class Char>
    class BasicTrivialTextStorage
    {
        using View = std::basic_string_view<Char>;

    public:
        BasicTrivialTextStorage() = default;

        MOVE_ONLY(BasicTrivialTextStorage);

        [[nodiscard]] auto Store(View str) -> View
        {
            return storage.emplace_back(str);
        }

        // Basically a delegate
        class StorageInterface
        {
        public:
            StorageInterface(BasicTrivialTextStorage& impl) : impl {&impl} {}
            COPYABLE(StorageInterface);

            [[nodiscard]] View Store(View str)
            {
                return impl->Store(str);
            }

        private:
            BasicTrivialTextStorage* impl;
        };

        static_assert(concepts::StableTextStorageInterface<StorageInterface, Char>);
        
        [[nodiscard]] StorageInterface GetInterface() { return {*this}; }

    private:
        std::deque<std::basic_string<Char>> storage; // Never moves the strings, so views of short (SSO) strings remain valid, too
    };

    using TrivialTextStorage = BasicTrivialTextStorage<char>;
    
} // namespace tagl
