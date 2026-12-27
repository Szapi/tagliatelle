#pragma once

#include "StableTextBuffer.hpp"
#include "TrivialTextStorage.hpp"

namespace tagl
{

    // Collects short strings in pages, and stores longer ones separately.
    // Both sizes are in bytes.
    template<std::size_t Threshold, std::size_t PageSize, class Char = char> requires (Threshold <= PageSize)
    class SizeSensitiveTextStorage
    {
    public:
        using View = std::basic_string_view<Char>;

        SizeSensitiveTextStorage() = default;
        
        [[nodiscard]] auto Store(const View str) -> View
        {
            return str.size() * sizeof(Char) > Threshold ? longStorage.Store(str) : shortStorage.Store(str);
        }

        // Basically a delegate
        class StorageInterface
        {
        public:
            StorageInterface(SizeSensitiveTextStorage& impl) : impl {&impl} {}
            COPYABLE(StorageInterface);

            [[nodiscard]] auto Store(const View str) -> View
            {
                return impl->Store(str);
            }

        private:
            SizeSensitiveTextStorage* impl;
        };

        static_assert(concepts::StableTextStorageInterface<StorageInterface, Char>);
        
        [[nodiscard]] StorageInterface GetInterface() { return {*this}; }

    private:
        StableTextBuffer<PageSize, Char> shortStorage;
        BasicTrivialTextStorage<Char> longStorage;
    };
    
} // namespace tagl
