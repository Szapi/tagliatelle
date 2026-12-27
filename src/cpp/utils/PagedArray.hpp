#pragma once

#include <algorithm>
#include <memory>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "Utils.hpp"
#include "FormatUtils.hpp"

namespace tagl
{

    template<class T, std::size_t PageSz>
    class PagedArray
    {
        static_assert(std::is_same_v<T, std::decay_t<T>>);
        static_assert(PageSz <= (1024u * 64u) / sizeof(T));

#ifdef ENFORCE_PAGED_ARRAY_PAGE_SIZE_CONSTRAINT
        static_assert(_detail::IsPowerOfTwo(PageSz), "PagedArray page size should be a power of 2");
#endif

        using Ref      = T&;
        using ConstRef = const T&;

        class Page
        {
            std::size_t freeSlots = PageSz;
            T* data; // Uninitialized storage for PageSz items

        public:
            Page() : data{ std::allocator<T>{}.allocate(PageSz) } {}

            ~Page()
            {
                if (data)
                {
                    Recycle();
                    std::allocator<T>{}.deallocate(data, PageSz);
                }
            }

            Page(Page&& src) noexcept : freeSlots{ std::exchange(src.freeSlots, 0) }
                                      , data{ std::exchange(src.data, nullptr) }
            {
            }

            Page& operator=(Page&& src) noexcept
            {
                std::swap(freeSlots, src.freeSlots);
                std::swap(data, src.data);
                return *this;
            }

            bool Empty() const { return PageSz == freeSlots; }

            std::size_t Size() const { return PageSz - freeSlots; }
            
            bool CanStore(std::size_t n) { return n <= freeSlots; }

            // Destroy all stored objects, but keep the allocated memory
            void Recycle()
            {
                auto ptr = data + Size();
                for (auto n = Size(); n --> 0;)
                    (--ptr)->~T();
                freeSlots = PageSz;
            }

            Ref At(const auto idx)
            {
                if (std::cmp_less(idx, 0) || std::cmp_greater_equal(idx, Size())) [[unlikely]]
                    throw std::runtime_error(F_("Item index {} is out of range, data size: {}", idx, Size()));
                return data[idx];
            }

            ConstRef At(auto idx) const { return const_cast<Page*>(this)->At(idx); }

            std::span<const T> Items() const { return { data, Size() }; }

            Ref EmplaceUnsafe(auto&&... args)
            {
                ASSERT(CanStore(1), "PagedArray page is already full");
                auto ptr = std::construct_at(data + Size(), std::forward<decltype(args)>(args)...);
                --freeSlots;
                return *ptr;
            }
        };

        Page& NthPage(const std::size_t idx)
        {
            ASSERT(
                _detail::ValidIndexZB(idx, pages),
                F_("Page index {} is out of range, number of pages: {}", idx, pages.size())
            );
            return pages.at(idx);
        }

        const Page& NthPage(const std::size_t idx) const
        {
            return const_cast<PagedArray*>(this)->NthPage(idx);
        }

    public:
        PagedArray() = default;

        MOVE_ONLY(PagedArray);

        [[nodiscard]] Ref At(const auto idxUntyped)
        {
            const auto idx     = static_cast<std::size_t>(idxUntyped);
            const auto pageIdx = idx / PageSz;
            const auto itemIdx = idx % PageSz;
            return NthPage(pageIdx).At(itemIdx);
        }
        
        [[nodiscard]] ConstRef At(const auto idxUntyped) const
        {
            return const_cast<PagedArray*>(this)->At(idxUntyped);
        }

        // The items stored in one page. Page N starts with the item at index N * PageSz.
        [[nodiscard]] std::span<const T> PageItems(const std::size_t pageIdx) const
        {
            return NthPage(pageIdx).Items();
        }

        void Clear()
        {
            pages.clear();
            currentPage = 0;
        }

        void Recycle()
        {
            std::ranges::for_each(pages | std::views::reverse, &Page::Recycle);
            currentPage = 0;
        }

        void Prune()
        {
            if (pages.empty())
                return;

            if (0 == currentPage && pages.front().Empty())
            {
                pages.clear();
                return;
            }

            const auto usedPages = currentPage + 1;
            while(pages.size() > usedPages)
                pages.pop_back();
        }

        template<class... Args>
        Ref Emplace(Args&&... args)
        {
            if (pages.empty()) [[unlikely]]
            {
                pages.emplace_back();
                currentPage = 0;
            }
            else if (!NthPage(currentPage).CanStore(1))
            {
                // Reuse the next recycled page if there is one
                if (currentPage + 1 == pages.size())
                    pages.emplace_back();
                ++currentPage;
            }
            return NthPage(currentPage).EmplaceUnsafe(std::forward<Args>(args)...);
        }

        [[nodiscard]] std::size_t Size() const
        {
            if (pages.empty())
                return 0;
            const auto fullPages = currentPage;
            return fullPages * PageSz + NthPage(currentPage).Size();
        }

    private:
        std::vector<Page> pages;
        std::size_t       currentPage = 0; // Zero-based index of the last non-empty page
    };

} // namespace tagl
