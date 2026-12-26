// SPDX-License-Identifier: MIT
//
// Written by Claude (Anthropic's AI model) to the requirements and design direction of the project's author.

#pragma once

#include <algorithm>
#include <bit>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <ranges>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include "DebugMacros.hpp"
#include "FormatUtils.hpp"

// auto_vector is a hybrid of a vector and a paged array.
//
// It starts small and doubles its capacity like std::vector. Once it reaches a full page (128 KB by default),
// it keeps adding pages of that size instead. No allocation gets larger than that, and growth no longer
// touches the existing items.
//
//                                  growth_mode::relocating         growth_mode::stable
//   Below one full page            one contiguous buffer           pages of n, n, 2n, 4n, ... items
//   Iterators                      random access                   bidirectional
//   operator[], insert, erase      yes                             no
//   References survive growth      once there is a full page       always
//   T has to be                    nothrow movable or copyable     anything, even immovable
//
// Iterator invalidation:
//   relocating  Growth invalidates all iterators, like std::deque. Within the capacity (see reserve), only
//               the past-the-end iterator is invalidated.
//   stable      Growth invalidates only the past-the-end iterator.
//   Moving from or swapping a container keeps iterators to its items valid.
//
// Compilers cannot vectorize a loop over paged iterators. Hot loops should use segments(), which yields
// the items as a sequence of std::span:
//
//   for (const auto segment : vec.segments())
//       for (auto& item : segment)
//           ...

namespace tagl
{

    enum class growth_mode
    {
        relocating, // Maximal locality: items are moved to a larger buffer until there is a full page
        stable      // Items never move: references and pointers to them stay valid
    };

    // Tells whether moving an object and destroying the source is equivalent to copying its bytes.
    // Can be specialized for types that satisfy this without being trivially copyable.
    template<class T>
    struct is_trivially_relocatable : std::bool_constant<std::is_trivially_copyable_v<T>> {};

    template<class T>
    inline constexpr bool is_trivially_relocatable_v = is_trivially_relocatable<T>::value;

    // A compromise, measured on Windows (NT heap). Containers of tens of megabytes grow faster with pages of 1 MB
    // or more, but smaller ones can get several times slower, because the heap does not reuse such large blocks.
    inline constexpr std::size_t default_page_bytes = 128u * 1024u;

    template<
        class T,
        growth_mode Mode      = growth_mode::relocating,
        class Allocator       = std::allocator<T>,
        std::size_t PageBytes = default_page_bytes
    >
    class auto_vector;

    template<class T, class Allocator = std::allocator<T>, std::size_t PageBytes = default_page_bytes>
    using stable_auto_vector = auto_vector<T, growth_mode::stable, Allocator, PageBytes>;

} // namespace tagl

namespace tagl::auto_vector_detail
{

// ----------------------------------------------------------------
// Memory layout

    // Size of the first allocation, not counting the bookkeeping data
    inline constexpr std::size_t initial_bytes = 64;

    [[nodiscard]] constexpr std::size_t round_up(const std::size_t n, const std::size_t multiple)
    {
        return (n + multiple - 1) / multiple * multiple;
    }

    // Raw memory is allocated in these units to get the right alignment from any allocator
    template<std::size_t Alignment>
    struct alignas(Alignment) memory_unit
    {
        std::byte bytes[Alignment];
    };

    // Allocates a header followed by the slots of the items
    template<class T, class Header, class Allocator>
    struct headed_memory
    {
        static constexpr std::size_t alignment    = std::max(alignof(T), alignof(Header));
        static constexpr std::size_t header_bytes = round_up(sizeof(Header), alignment);

        using unit        = memory_unit<alignment>;
        using unit_alloc  = std::allocator_traits<Allocator>::template rebind_alloc<unit>;
        using unit_traits = std::allocator_traits<unit_alloc>;

        [[nodiscard]] static constexpr std::size_t units(const std::size_t slots)
        {
            return round_up(header_bytes + slots * sizeof(T), alignment) / alignment;
        }

        [[nodiscard]] static Header* allocate(const Allocator& alloc, const std::size_t slots)
        {
            unit_alloc rebound(alloc);
            return ::new (static_cast<void*>(unit_traits::allocate(rebound, units(slots)))) Header{};
        }

        static void deallocate(const Allocator& alloc, Header* const header, const std::size_t slots) noexcept
        {
            unit_alloc rebound(alloc);
            unit_traits::deallocate(rebound, reinterpret_cast<unit*>(header), units(slots));
        }

        [[nodiscard]] static T* items(Header* const header) noexcept
        {
            return reinterpret_cast<T*>(reinterpret_cast<std::byte*>(header) + header_bytes);
        }
    };

    template<class T>
    [[nodiscard]] constexpr std::size_t initial_slots(const std::size_t max_slots)
    {
        return std::min(max_slots, std::bit_floor(std::max<std::size_t>(1, initial_bytes / sizeof(T))));
    }

// ----------------------------------------------------------------
// Object lifetime

    template<class Allocator, class T, class... Args>
    concept has_custom_construct = requires(Allocator& alloc, T* ptr, Args&&... args)
    {
        alloc.construct(ptr, std::forward<Args>(args)...);
    };

    template<class Allocator, class T>
    concept has_custom_destroy = requires(Allocator& alloc, T* ptr) { alloc.destroy(ptr); };

    template<class Allocator, class T>
    void destroy(Allocator& alloc, T* first, T* const last) noexcept
    {
        if constexpr (!std::is_trivially_destructible_v<T> || has_custom_destroy<Allocator, T>)
            for (; first != last; ++first)
                std::allocator_traits<Allocator>::destroy(alloc, first);
    }

    // Destroys the items constructed so far, unless released
    template<class Allocator, class T>
    struct construction_guard
    {
        Allocator& alloc;
        T*         first;
        T*         last = first;

        construction_guard(Allocator& allocator, T* const dst) : alloc{allocator}, first{dst} {}
        construction_guard(const construction_guard&) = delete;
        construction_guard& operator=(const construction_guard&) = delete;
        ~construction_guard() { auto_vector_detail::destroy(alloc, first, last); }

        void release() noexcept { first = last; }
    };

    // Calls construct_one(slot) for n slots. If it throws, the items constructed so far are destroyed.
    template<class Allocator, class T>
    void construct_each(Allocator& alloc, T* const dst, const std::size_t n, auto construct_one)
    {
        construction_guard<Allocator, T> guard{alloc, dst};
        for (T* const end = dst + n; guard.last != end; ++guard.last)
            construct_one(guard.last);
        guard.release();
    }

    // Moves n items to uninitialized memory and ends the lifetime of the originals.
    // If an exception is thrown, the originals are unchanged.
    template<class Allocator, class T>
    void relocate(Allocator& alloc, T* const src, const std::size_t n, T* const dst)
    {
        static_assert(std::is_nothrow_move_constructible_v<T> || std::is_copy_constructible_v<T>
                          || is_trivially_relocatable_v<T>,
                      "The items can be neither moved without throwing nor copied: use growth_mode::stable");

        using traits = std::allocator_traits<Allocator>;

        if constexpr (is_trivially_relocatable_v<T> && !has_custom_construct<Allocator, T, T&&>
                      && !has_custom_destroy<Allocator, T>)
        {
            if (n != 0)
                std::memcpy(static_cast<void*>(dst), static_cast<const void*>(src), n * sizeof(T));
        }
        else if constexpr (std::is_nothrow_move_constructible_v<T>)
        {
            for (std::size_t i = 0; i < n; ++i)
            {
                traits::construct(alloc, dst + i, std::move(src[i]));
                traits::destroy(alloc, src + i);
            }
        }
        else
        {
            const T* from = src;
            construct_each(alloc, dst, n, [&](T* const slot) { traits::construct(alloc, slot, *from++); });
            auto_vector_detail::destroy(alloc, src, src + n);
        }
    }

    [[noreturn]] inline void throw_length_error()
    {
        throw std::length_error("auto_vector: too many items");
    }

    template<class Allocator>
    [[nodiscard]] constexpr std::size_t max_items(const Allocator& alloc) noexcept
    {
        using traits = std::allocator_traits<Allocator>;
        constexpr auto max_bytes = static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max());
        return std::min<std::size_t>(max_bytes / sizeof(typename traits::value_type), traits::max_size(alloc));
    }

    // The insertion point, returned by the functions that change it out of line
    template<class T>
    struct tail_position
    {
        T* cur;
        T* page_end;
    };

// ----------------------------------------------------------------
// Relocating mode

    // Slots of a full page. A power of two, so that finding an item takes only a shift and a mask.
    template<class T, std::size_t PageBytes>
    inline constexpr std::size_t relocating_page_slots = std::bit_floor(std::max<std::size_t>(1, PageBytes / sizeof(T)));

    template<class T, class Allocator, std::size_t PageBytes>
    class relocating_storage;

    template<class T, std::size_t PageBytes, bool Const>
    class relocating_iterator
    {
        template<class, class, std::size_t>
        friend class relocating_storage;
        template<class, std::size_t, bool>
        friend class relocating_iterator;
        template<class>
        friend class segment_iterator;
        template<class, growth_mode, class, std::size_t>
        friend class tagl::auto_vector;

    public:
        using iterator_category = std::random_access_iterator_tag;
        using value_type        = T;
        using difference_type   = std::ptrdiff_t;
        using reference         = std::conditional_t<Const, const T&, T&>;
        using pointer           = std::conditional_t<Const, const T*, T*>;

        relocating_iterator() = default;

        // A template, because otherwise it would replace the copy constructor of the non-const iterator
        template<bool OtherConst> requires (Const && !OtherConst)
        relocating_iterator(const relocating_iterator<T, PageBytes, OtherConst>& other) noexcept
            : cur{other.cur}, page_end{other.page_end}, table_slot{other.table_slot}
        {
        }

        [[nodiscard]] reference operator*() const noexcept { return *cur; }
        [[nodiscard]] pointer operator->() const noexcept { return cur; }
        [[nodiscard]] reference operator[](const difference_type n) const noexcept { return *(*this + n); }

        relocating_iterator& operator++() noexcept
        {
            ++cur;
            if (address(cur) == page_end) [[unlikely]]
                next_segment();
            return *this;
        }

        relocating_iterator& operator--() noexcept
        {
            if (cur == page_begin()) [[unlikely]]
            {
                enter_page(table_slot - 1);
                cur += page_slots();
            }
            --cur;
            return *this;
        }

        relocating_iterator operator++(int) noexcept { auto old = *this; ++*this; return old; }
        relocating_iterator operator--(int) noexcept { auto old = *this; --*this; return old; }

        relocating_iterator& operator+=(const difference_type n) noexcept
        {
            const difference_type offset = (cur - page_begin()) + n;
            if (offset >= 0 && offset < page_slots()) [[likely]]
            {
                cur += n;
            }
            else
            {
                // Both operations round down for negative offsets, too
                enter_page(table_slot + (offset >> std::countr_zero(relocating_page_slots<T, PageBytes>)));
                cur += offset & (page_slots() - 1);
            }
            return *this;
        }

        relocating_iterator& operator-=(const difference_type n) noexcept { return *this += -n; }

        [[nodiscard]] friend relocating_iterator operator+(relocating_iterator it, const difference_type n) noexcept
        {
            return it += n;
        }

        [[nodiscard]] friend relocating_iterator operator+(const difference_type n, relocating_iterator it) noexcept
        {
            return it += n;
        }

        [[nodiscard]] friend relocating_iterator operator-(relocating_iterator it, const difference_type n) noexcept
        {
            return it -= n;
        }

        template<bool OtherConst>
        [[nodiscard]] difference_type operator-(const relocating_iterator<T, PageBytes, OtherConst>& other) const noexcept
        {
            return (table_slot - other.table_slot) * page_slots()
                 + (cur - page_begin()) - (other.cur - other.page_begin());
        }

        template<bool OtherConst>
        [[nodiscard]] bool operator==(const relocating_iterator<T, PageBytes, OtherConst>& other) const noexcept
        {
            return cur == other.cur;
        }

        template<bool OtherConst>
        [[nodiscard]] std::strong_ordering
        operator<=>(const relocating_iterator<T, PageBytes, OtherConst>& other) const noexcept
        {
            if (table_slot != other.table_slot)
                return std::compare_three_way{}(table_slot, other.table_slot);
            return std::compare_three_way{}(static_cast<const T*>(cur), static_cast<const T*>(other.cur));
        }

    private:
        relocating_iterator(T* const item, T* const* const slot) noexcept
            : cur{item}, page_end{address(*slot) + page_bytes()}, table_slot{slot}
        {
        }

        [[nodiscard]] static std::uintptr_t address(const T* const ptr) noexcept
        {
            return reinterpret_cast<std::uintptr_t>(ptr);
        }

        [[nodiscard]] static constexpr difference_type page_slots() noexcept
        {
            return static_cast<difference_type>(relocating_page_slots<T, PageBytes>);
        }

        [[nodiscard]] static constexpr std::size_t page_bytes() noexcept
        {
            return relocating_page_slots<T, PageBytes> * sizeof(T);
        }

        [[nodiscard]] T* page_begin() const noexcept { return reinterpret_cast<T*>(page_end - page_bytes()); }

        [[nodiscard]] bool same_segment(const relocating_iterator& other) const noexcept
        {
            return table_slot == other.table_slot;
        }

        [[nodiscard]] T* segment_end() const noexcept { return reinterpret_cast<T*>(page_end); }

        // If there is no next page, this reads the null entry that terminates the page table
        void next_segment() noexcept { enter_page(table_slot + 1); }

        void enter_page(T* const* const slot) noexcept
        {
            table_slot = slot;
            cur        = *slot;
            page_end   = address(*slot) + page_bytes();
        }

        T*             cur        = nullptr;
        std::uintptr_t page_end   = page_bytes(); // The end of a full page. An integer, because the page can be
                                                  // smaller than that in the small phase, or missing (null).
        T* const*      table_slot = nullptr;      // Page table entry of the page
    };

    // Has two phases:
    //   small: a single buffer with less slots than a full page. Its header is a page table with one entry.
    //   paged: any number of full pages, and a separately allocated page table.
    // The page table is null-terminated in both phases.
    template<class T, class Allocator, std::size_t PageBytes>
    class relocating_storage
    {
        struct small_header { T* table[2]; };

        using traits       = std::allocator_traits<Allocator>;
        using small_memory = headed_memory<T, small_header, Allocator>;
        using table_alloc  = traits::template rebind_alloc<T*>;
        using table_traits = std::allocator_traits<table_alloc>;

        static constexpr T* empty_table[1] = {nullptr};

        static constexpr std::size_t min_table_capacity = 8;

        [[nodiscard]] static constexpr std::size_t page_slots() noexcept { return relocating_page_slots<T, PageBytes>; }

    public:
        using iterator       = relocating_iterator<T, PageBytes, false>;
        using const_iterator = relocating_iterator<T, PageBytes, true>;

        explicit relocating_storage(const Allocator& allocator) noexcept : alloc{allocator} {}

        relocating_storage(relocating_storage&& src) noexcept : alloc{std::move(src.alloc)} { swap_items(src); }

        relocating_storage& operator=(relocating_storage&&) = delete;

        ~relocating_storage() { release(); }

        void swap_items(relocating_storage& other) noexcept
        {
            std::swap(cur, other.cur);
            std::swap(page_end, other.page_end);
            std::swap(table_slot, other.table_slot);
            std::swap(table, other.table);
            std::swap(table_capacity, other.table_capacity);
            std::swap(pages, other.pages);
        }

        [[nodiscard]] iterator begin() const noexcept { return {*table, table}; }

        [[nodiscard]] iterator end() const noexcept
        {
            // The end of a full page is represented by the beginning of the next one
            if (cur - *table_slot == static_cast<std::ptrdiff_t>(page_slots())) [[unlikely]]
                return {table_slot[1], table_slot + 1};
            return {cur, table_slot};
        }

        [[nodiscard]] std::size_t size() const noexcept
        {
            return static_cast<std::size_t>(table_slot - table) * page_slots()
                 + static_cast<std::size_t>(cur - *table_slot);
        }

        [[nodiscard]] std::size_t capacity() const noexcept
        {
            return is_paged() ? pages * page_slots() : static_cast<std::size_t>(page_end - *table);
        }

        [[nodiscard]] T& at_index(const std::size_t idx) const noexcept
        {
            return table[idx / page_slots()][idx % page_slots()];
        }

        // Constructs an item when the current page is full
        template<class... Args>
        [[gnu::noinline]] tail_position<T> emplace_slow(Args&&... args)
        {
            if (!is_paged())
            {
                const auto count = size();
                const auto next  = allocate_buffer(next_small_slots());
                try
                {
                    // Must precede the relocation, because the arguments may refer to an existing item
                    construction_guard<Allocator, T> guard{alloc, next.items + count};
                    traits::construct(alloc, guard.last, std::forward<Args>(args)...);
                    ++guard.last;
                    relocate(alloc, *table, count, next.items);
                    guard.release();
                }
                catch (...)
                {
                    deallocate_buffer(next);
                    throw;
                }
                adopt(next, count + 1);
                return {cur, page_end};
            }

            if (!table_slot[1])
                add_page();
            traits::construct(alloc, table_slot[1], std::forward<Args>(args)...);
            commit(1);
            return {cur, page_end};
        }

        // The next contiguous free slots
        [[nodiscard]] std::span<T> free_run() const noexcept
        {
            if (cur != page_end)
                return {cur, page_end};
            return {table_slot[1], page_slots()};
        }

        // Takes over n > 0 items constructed at the beginning of free_run()
        void commit(const std::size_t n) noexcept
        {
            if (cur == page_end)
                enter_page(table_slot + 1);
            cur += n;
        }

        void pop_back() noexcept
        {
            traits::destroy(alloc, --cur);
            if (cur == *table_slot && table_slot != table) [[unlikely]]
            {
                enter_page(table_slot - 1);
                cur = page_end;
            }
        }

        void truncate(const std::size_t new_size) noexcept
        {
            const auto old_size = size();
            for (auto idx = new_size; idx < old_size;)
            {
                T* const   first = table[idx / page_slots()] + idx % page_slots();
                const auto count = std::min(old_size - idx, page_slots() - idx % page_slots());
                auto_vector_detail::destroy(alloc, first, first + count);
                idx += count;
            }

            if (new_size == 0)
            {
                table_slot = table;
                cur        = *table;
            }
            else
            {
                table_slot = table + (new_size - 1) / page_slots();
                cur        = *table_slot + (new_size - 1) % page_slots() + 1;
            }
            if (is_paged())
                page_end = *table_slot + page_slots();
        }

        void reserve(const std::size_t n)
        {
            if (n <= capacity())
                return;
            if (n > max_items(alloc))
                throw_length_error();

            if (!is_paged())
                reallocate(std::min(n, page_slots()));

            const auto needed_pages = (n - 1) / page_slots() + 1;
            if (is_paged() && needed_pages > table_capacity)
                grow_table(needed_pages);
            while (capacity() < n)
                add_page();
        }

        // Makes room for n more items, but keeps the growth geometric
        void reserve_more(const std::size_t n)
        {
            if (n > max_items(alloc) - size())
                throw_length_error();
            const auto needed = size() + n;
            if (needed > capacity())
                reserve(is_paged() ? needed : std::max(needed, next_small_slots()));
        }

        void shrink_to_fit() noexcept
        {
            if (size() == 0)
                return release();

            if (is_paged())
            {
                for (const auto used = static_cast<std::size_t>(table_slot - table) + 1; pages > used;)
                {
                    traits::deallocate(alloc, table[--pages], page_slots());
                    table[pages] = nullptr;
                }
            }
            else if (cur != page_end)
            {
                try
                {
                    reallocate(size());
                }
                catch (...)
                {
                    // The request is non-binding, and nothing has changed
                }
            }
        }

        // Destroys the items and frees all memory
        void release() noexcept
        {
            if (pages == 0)
                return;

            truncate(0);
            while (pages > 1)
                traits::deallocate(alloc, table[--pages], page_slots());
            deallocate_buffer(current_buffer());

            table          = const_cast<T**>(empty_table);
            table_slot     = table;
            table_capacity = 0;
            pages          = 0;
            cur            = nullptr;
            page_end       = nullptr;
        }

    private:
        // The first page together with its page table
        struct buffer
        {
            T**         table;
            std::size_t table_capacity; // Zero in the small phase
            T*          items;
            std::size_t slots;
        };

        [[nodiscard]] bool is_paged() const noexcept { return table_capacity != 0; }

        [[nodiscard]] std::size_t next_small_slots() const noexcept
        {
            return pages == 0 ? initial_slots<T>(page_slots()) : std::min(capacity() * 2, page_slots());
        }

        [[nodiscard]] buffer current_buffer() const noexcept
        {
            return {table, table_capacity, *table, static_cast<std::size_t>(page_end - *table)};
        }

        [[nodiscard]] buffer allocate_buffer(const std::size_t slots)
        {
            if (slots < page_slots())
            {
                auto* const header = small_memory::allocate(alloc, slots);
                header->table[0]   = small_memory::items(header);
                return {header->table, 0, header->table[0], slots};
            }

            T** const new_table = allocate_table(min_table_capacity);
            try
            {
                new_table[0] = traits::allocate(alloc, page_slots());
            }
            catch (...)
            {
                deallocate_table(new_table, min_table_capacity);
                throw;
            }
            return {new_table, min_table_capacity, new_table[0], page_slots()};
        }

        void deallocate_buffer(const buffer& buf) noexcept
        {
            if (buf.table_capacity == 0)
            {
                small_memory::deallocate(alloc, reinterpret_cast<small_header*>(buf.table), buf.slots);
                return;
            }
            traits::deallocate(alloc, buf.items, page_slots());
            deallocate_table(buf.table, buf.table_capacity);
        }

        // Replaces the current buffer, whose items must have been relocated already
        void adopt(const buffer& next, const std::size_t count) noexcept
        {
            if (pages != 0)
                deallocate_buffer(current_buffer());
            table          = next.table;
            table_slot     = next.table;
            table_capacity = next.table_capacity;
            pages          = 1;
            cur            = next.items + count;
            page_end       = next.items + next.slots;
        }

        void reallocate(const std::size_t slots)
        {
            const auto count = size();
            const auto next  = allocate_buffer(slots);
            try
            {
                relocate(alloc, *table, count, next.items);
            }
            catch (...)
            {
                deallocate_buffer(next);
                throw;
            }
            adopt(next, count);
        }

        [[nodiscard]] T** allocate_table(const std::size_t entries)
        {
            table_alloc rebound(alloc);
            T** const new_table = table_traits::allocate(rebound, entries + 1);
            std::uninitialized_fill_n(new_table, entries + 1, nullptr);
            return new_table;
        }

        void deallocate_table(T** const old_table, const std::size_t entries) noexcept
        {
            table_alloc rebound(alloc);
            table_traits::deallocate(rebound, old_table, entries + 1);
        }

        void grow_table(const std::size_t min_entries)
        {
            const auto new_capacity = std::max(min_entries, table_capacity * 2);
            T** const  new_table    = allocate_table(new_capacity);
            std::copy_n(table, pages, new_table);
            table_slot = new_table + (table_slot - table);
            deallocate_table(table, table_capacity);
            table          = new_table;
            table_capacity = new_capacity;
        }

        void add_page()
        {
            if (pages == table_capacity)
                grow_table(pages + 1);
            table[pages] = traits::allocate(alloc, page_slots());
            ++pages;
        }

        void enter_page(T** const slot) noexcept
        {
            table_slot = slot;
            cur        = *slot;
            page_end   = *slot + page_slots();
        }

    public:
        // The current page is empty only if there are no items at all
        T*          cur            = nullptr;                       // The next free slot
        T*          page_end       = nullptr;                       // The end of the current page
    private:
        T**         table_slot     = const_cast<T**>(empty_table);  // Page table entry of the current page
        T**         table          = const_cast<T**>(empty_table);
        std::size_t table_capacity = 0;                             // Without the terminating null, zero in the small phase
        std::size_t pages          = 0;                             // Allocated pages
    public:
        [[no_unique_address]] Allocator alloc;
    };

// ----------------------------------------------------------------
// Stable mode

    // Header of a page, followed by the items
    template<class T>
    struct stable_page
    {
        stable_page* prev         = nullptr;
        stable_page* next         = nullptr;
        T*           slots_end    = nullptr;
        std::size_t  slots_before = 0; // Total number of slots in the preceding pages

        [[nodiscard]] T* items() noexcept
        {
            return reinterpret_cast<T*>(reinterpret_cast<std::byte*>(this)
                                        + round_up(sizeof(stable_page), std::max(alignof(T), alignof(stable_page))));
        }

        [[nodiscard]] std::size_t slots() noexcept { return static_cast<std::size_t>(slots_end - items()); }
    };

    template<class T, class Allocator, std::size_t PageBytes>
    class stable_storage;

    template<class T, bool Const>
    class stable_iterator
    {
        template<class, class, std::size_t>
        friend class stable_storage;
        template<class, bool>
        friend class stable_iterator;
        template<class>
        friend class segment_iterator;

    public:
        using iterator_category = std::bidirectional_iterator_tag;
        using value_type        = T;
        using difference_type   = std::ptrdiff_t;
        using reference         = std::conditional_t<Const, const T&, T&>;
        using pointer           = std::conditional_t<Const, const T*, T*>;

        stable_iterator() = default;

        // A template, because otherwise it would replace the copy constructor of the non-const iterator
        template<bool OtherConst> requires (Const && !OtherConst)
        stable_iterator(const stable_iterator<T, OtherConst>& other) noexcept
            : cur{other.cur}, page_end{other.page_end}, page{other.page}
        {
        }

        [[nodiscard]] reference operator*() const noexcept { return *cur; }
        [[nodiscard]] pointer operator->() const noexcept { return cur; }

        stable_iterator& operator++() noexcept
        {
            ++cur;
            if (cur == page_end) [[unlikely]]
                next_segment();
            return *this;
        }

        stable_iterator& operator--() noexcept
        {
            if (cur == page->items()) [[unlikely]]
            {
                page     = page->prev;
                page_end = page->slots_end;
                cur      = page_end;
            }
            --cur;
            return *this;
        }

        stable_iterator operator++(int) noexcept { auto old = *this; ++*this; return old; }
        stable_iterator operator--(int) noexcept { auto old = *this; --*this; return old; }

        template<bool OtherConst>
        [[nodiscard]] bool operator==(const stable_iterator<T, OtherConst>& other) const noexcept
        {
            return cur == other.cur && page == other.page;
        }

    private:
        stable_iterator(T* const item, T* const end, stable_page<T>* const owner) noexcept
            : cur{item}, page_end{end}, page{owner}
        {
        }

        [[nodiscard]] bool same_segment(const stable_iterator& other) const noexcept { return page == other.page; }
        [[nodiscard]] T* segment_end() const noexcept { return page_end; }

        // Stays at the end of the last page
        void next_segment() noexcept
        {
            if (page->next)
            {
                page     = page->next;
                page_end = page->slots_end;
                cur      = page->items();
            }
        }

        T*              cur      = nullptr;
        T*              page_end = nullptr;
        stable_page<T>* page     = nullptr;
    };

    // A doubly linked list of pages. Their size grows until they reach PageBytes.
    template<class T, class Allocator, std::size_t PageBytes>
    class stable_storage
    {
        using traits = std::allocator_traits<Allocator>;
        using page   = stable_page<T>;
        using memory = headed_memory<T, page, Allocator>;

        [[nodiscard]] static constexpr std::size_t max_page_slots() noexcept
        {
            constexpr auto header = memory::header_bytes;
            return PageBytes > header ? std::max<std::size_t>(1, (PageBytes - header) / sizeof(T)) : 1;
        }

    public:
        using iterator       = stable_iterator<T, false>;
        using const_iterator = stable_iterator<T, true>;

        explicit stable_storage(const Allocator& allocator) noexcept : alloc{allocator} {}

        stable_storage(stable_storage&& src) noexcept : alloc{std::move(src.alloc)} { swap_items(src); }

        stable_storage& operator=(stable_storage&&) = delete;

        ~stable_storage() { release(); }

        void swap_items(stable_storage& other) noexcept
        {
            std::swap(cur, other.cur);
            std::swap(page_end, other.page_end);
            std::swap(current, other.current);
            std::swap(first, other.first);
            std::swap(last, other.last);
        }

        [[nodiscard]] iterator begin() const noexcept
        {
            return first ? iterator{first->items(), first->slots_end, first} : iterator{};
        }

        [[nodiscard]] iterator end() const noexcept
        {
            iterator it{cur, page_end, current};
            // The end of a full page is represented by the beginning of the next one, if there is one
            if (cur == page_end && current)
                it.next_segment();
            return it;
        }

        [[nodiscard]] std::size_t size() const noexcept
        {
            return current ? current->slots_before + static_cast<std::size_t>(cur - current->items()) : 0;
        }

        [[nodiscard]] std::size_t capacity() const noexcept { return last ? last->slots_before + last->slots() : 0; }

        // Constructs an item when the current page is full
        template<class... Args>
        [[gnu::noinline]] tail_position<T> emplace_slow(Args&&... args)
        {
            if (cur == page_end && !(current && current->next))
                add_page(next_page_slots());
            traits::construct(alloc, free_run().data(), std::forward<Args>(args)...);
            commit(1);
            return {cur, page_end};
        }

        // The next contiguous free slots
        [[nodiscard]] std::span<T> free_run() const noexcept
        {
            if (cur != page_end)
                return {cur, page_end};
            return {current->next->items(), current->next->slots_end};
        }

        // Takes over n > 0 items constructed at the beginning of free_run()
        void commit(const std::size_t n) noexcept
        {
            if (cur == page_end)
            {
                enter_page(current->next);
                cur = current->items();
            }
            cur += n;
        }

        void pop_back() noexcept
        {
            traits::destroy(alloc, --cur);
            if (cur == current->items() && current != first) [[unlikely]]
            {
                enter_page(current->prev);
                cur = page_end;
            }
        }

        void truncate(const std::size_t new_size) noexcept
        {
            if (!current)
                return;

            while (current != first && current->slots_before >= new_size)
            {
                auto_vector_detail::destroy(alloc, current->items(), cur);
                enter_page(current->prev);
                cur = page_end;
            }
            T* const new_end = current->items() + (new_size - current->slots_before);
            auto_vector_detail::destroy(alloc, new_end, cur);
            cur = new_end;
        }

        void reserve(const std::size_t n)
        {
            if (n > max_items(alloc))
                throw_length_error();
            while (capacity() < n)
                add_page(std::min(max_page_slots(), std::max(n - capacity(), next_page_slots())));
        }

        // Makes room for n more items
        void reserve_more(const std::size_t n)
        {
            if (n > max_items(alloc) - size())
                throw_length_error();
            reserve(size() + n);
        }

        void shrink_to_fit() noexcept
        {
            if (size() == 0)
                return release();
            free_pages_after(current);
        }

        // Destroys the items and frees all memory
        void release() noexcept
        {
            if (!first)
                return;

            truncate(0);
            free_pages_after(first);
            memory::deallocate(alloc, first, first->slots());
            first    = nullptr;
            last     = nullptr;
            current  = nullptr;
            cur      = nullptr;
            page_end = nullptr;
        }

    private:
        [[nodiscard]] std::size_t next_page_slots() const noexcept
        {
            return first ? std::min(capacity(), max_page_slots()) : initial_slots<T>(max_page_slots());
        }

        void add_page(const std::size_t slots)
        {
            page* const added   = memory::allocate(alloc, slots);
            added->prev         = last;
            added->slots_end    = added->items() + slots;
            added->slots_before = capacity();

            if (last)
            {
                last->next = added;
            }
            else
            {
                first = added;
                enter_page(added);
                cur = added->items();
            }
            last = added;
        }

        void free_pages_after(page* const kept) noexcept
        {
            while (last != kept)
            {
                page* const unused = std::exchange(last, last->prev);
                memory::deallocate(alloc, unused, unused->slots());
            }
            last->next = nullptr;
        }

        void enter_page(page* const entered) noexcept
        {
            current  = entered;
            page_end = entered->slots_end;
        }

    public:
        // The current page is empty only if there are no items at all
        T*    cur      = nullptr; // The next free slot
        T*    page_end = nullptr; // The end of the current page
    private:
        page* current  = nullptr;
        page* first    = nullptr;
        page* last     = nullptr;
    public:
        [[no_unique_address]] Allocator alloc;
    };

// ----------------------------------------------------------------
// Segments

    // Iterates over the contiguous parts of a range given by a pair of auto_vector iterators
    template<class Iterator>
    class segment_iterator
    {
    public:
        using iterator_concept  = std::forward_iterator_tag;
        using iterator_category = std::input_iterator_tag; // Because dereferencing returns a value
        using value_type        = std::span<std::remove_reference_t<typename Iterator::reference>>;
        using difference_type   = std::ptrdiff_t;
        using reference         = value_type;
        using pointer           = void;

        segment_iterator() = default;
        segment_iterator(const Iterator begin, const Iterator end) noexcept : it{begin}, last{end} {}

        [[nodiscard]] value_type operator*() const noexcept
        {
            return {it.cur, it.same_segment(last) ? last.cur : it.segment_end()};
        }

        segment_iterator& operator++() noexcept
        {
            if (it.same_segment(last))
                it = last;
            else
                it.next_segment();
            return *this;
        }

        segment_iterator operator++(int) noexcept { auto old = *this; ++*this; return old; }

        [[nodiscard]] bool operator==(const segment_iterator& other) const noexcept { return it == other.it; }

    private:
        Iterator it;
        Iterator last;
    };

// ----------------------------------------------------------------
// Miscellaneous

    template<class T, growth_mode Mode, class Allocator, std::size_t PageBytes>
    using storage_for = std::conditional_t<
        Mode == growth_mode::relocating,
        relocating_storage<T, Allocator, PageBytes>,
        stable_storage<T, Allocator, PageBytes>
    >;

    template<class Range, class T>
    concept container_compatible_range = std::ranges::input_range<Range>
        && std::convertible_to<std::ranges::range_reference_t<Range>, T>;

    // Falls back to operator< for types without operator<=>
    struct synth_three_way
    {
        template<class T>
        [[nodiscard]] constexpr auto operator()(const T& lhs, const T& rhs) const
        {
            if constexpr (std::three_way_comparable<T>)
                return lhs <=> rhs;
            else if (lhs < rhs)
                return std::weak_ordering::less;
            else if (rhs < lhs)
                return std::weak_ordering::greater;
            else
                return std::weak_ordering::equivalent;
        }
    };

} // namespace tagl::auto_vector_detail

namespace tagl
{

    template<class T, growth_mode Mode, class Allocator, std::size_t PageBytes>
    class auto_vector
    {
        static_assert(std::is_same_v<T, std::remove_cv_t<T>> && std::is_object_v<T>);
        static_assert(std::is_same_v<typename std::allocator_traits<Allocator>::value_type, T>);
        static_assert(std::is_same_v<typename std::allocator_traits<Allocator>::pointer, T*>,
                      "auto_vector does not support fancy pointers");
        static_assert(PageBytes > 0);

        using traits       = std::allocator_traits<Allocator>;
        using storage_type = auto_vector_detail::storage_for<T, Mode, Allocator, PageBytes>;

        static constexpr bool is_relocating = Mode == growth_mode::relocating;

        static constexpr bool steals_on_move =
            traits::propagate_on_container_move_assignment::value || traits::is_always_equal::value;

        static constexpr bool swaps_safely =
            traits::propagate_on_container_swap::value || traits::is_always_equal::value;

    public:
        using value_type             = T;
        using allocator_type         = Allocator;
        using size_type              = std::size_t;
        using difference_type        = std::ptrdiff_t;
        using reference              = T&;
        using const_reference        = const T&;
        using pointer                = T*;
        using const_pointer          = const T*;
        using iterator               = storage_type::iterator;
        using const_iterator         = storage_type::const_iterator;
        using reverse_iterator       = std::reverse_iterator<iterator>;
        using const_reverse_iterator = std::reverse_iterator<const_iterator>;
        using segment_range          = std::ranges::subrange<auto_vector_detail::segment_iterator<iterator>>;
        using const_segment_range    = std::ranges::subrange<auto_vector_detail::segment_iterator<const_iterator>>;

    // ------------------------------------------------------------
    // Construction, assignment

        auto_vector() noexcept(noexcept(Allocator())) : auto_vector(Allocator()) {}

        explicit auto_vector(const Allocator& alloc) noexcept : storage{alloc} {}

        explicit auto_vector(const size_type count, const Allocator& alloc = Allocator()) : storage{alloc}
        {
            append_default(count);
        }

        auto_vector(const size_type count, const T& value, const Allocator& alloc = Allocator()) : storage{alloc}
        {
            append_fill(count, value);
        }

        template<std::input_iterator Iterator>
        auto_vector(Iterator first, Iterator last, const Allocator& alloc = Allocator()) : storage{alloc}
        {
            append_range(std::ranges::subrange(std::move(first), std::move(last)));
        }

        template<auto_vector_detail::container_compatible_range<T> Range>
        auto_vector(std::from_range_t, Range&& range, const Allocator& alloc = Allocator()) : storage{alloc}
        {
            append_range(std::forward<Range>(range));
        }

        auto_vector(const std::initializer_list<T> items, const Allocator& alloc = Allocator()) : storage{alloc}
        {
            append_range(items);
        }

        auto_vector(const auto_vector& src)
            : auto_vector(src, traits::select_on_container_copy_construction(src.storage.alloc))
        {
        }

        auto_vector(const auto_vector& src, const std::type_identity_t<Allocator>& alloc) : storage{alloc}
        {
            append_segments(src);
        }

        auto_vector(auto_vector&& src) noexcept = default;

        auto_vector(auto_vector&& src, const std::type_identity_t<Allocator>& alloc)
            noexcept(traits::is_always_equal::value) : storage{alloc}
        {
            take_items(src);
        }

        ~auto_vector() = default;

        auto_vector& operator=(const auto_vector& src)
        {
            if (this == &src)
                return *this;

            if constexpr (traits::propagate_on_container_copy_assignment::value)
            {
                if (storage.alloc != src.storage.alloc)
                    storage.release();
                storage.alloc = src.storage.alloc;
            }
            clear();
            append_segments(src);
            return *this;
        }

        auto_vector& operator=(auto_vector&& src) noexcept(steals_on_move)
        {
            if (this == &src)
                return *this;

            if constexpr (traits::propagate_on_container_move_assignment::value)
            {
                storage.release();
                storage.alloc = std::move(src.storage.alloc);
                storage.swap_items(src.storage);
            }
            else
            {
                take_items(src);
            }
            return *this;
        }

        auto_vector& operator=(const std::initializer_list<T> items)
        {
            assign_range(items);
            return *this;
        }

        void assign(const size_type count, const T& value)
        {
            const T copy(value); // The value may be an item of this container
            clear();
            append_fill(count, copy);
        }

        template<std::input_iterator Iterator>
        void assign(Iterator first, Iterator last)
        {
            assign_range(std::ranges::subrange(std::move(first), std::move(last)));
        }

        void assign(const std::initializer_list<T> items) { assign_range(items); }

        // The range must not refer to items of this container
        template<auto_vector_detail::container_compatible_range<T> Range>
        void assign_range(Range&& range)
        {
            clear();
            append_range(std::forward<Range>(range));
        }

        void swap(auto_vector& other) noexcept(swaps_safely)
        {
            if constexpr (traits::propagate_on_container_swap::value)
            {
                using std::swap;
                swap(storage.alloc, other.storage.alloc);
            }
            else if constexpr (!traits::is_always_equal::value)
            {
                ASSERT(storage.alloc == other.storage.alloc, "auto_vector: cannot swap items of unequal allocators");
            }
            storage.swap_items(other.storage);
        }

        friend void swap(auto_vector& lhs, auto_vector& rhs) noexcept(swaps_safely) { lhs.swap(rhs); }

        [[nodiscard]] allocator_type get_allocator() const noexcept { return storage.alloc; }

    // ------------------------------------------------------------
    // Iterators

        [[nodiscard]] iterator       begin()        noexcept { return storage.begin(); }
        [[nodiscard]] const_iterator begin()  const noexcept { return storage.begin(); }
        [[nodiscard]] const_iterator cbegin() const noexcept { return storage.begin(); }
        [[nodiscard]] iterator       end()          noexcept { return storage.end(); }
        [[nodiscard]] const_iterator end()    const noexcept { return storage.end(); }
        [[nodiscard]] const_iterator cend()   const noexcept { return storage.end(); }

        [[nodiscard]] reverse_iterator       rbegin()        noexcept { return reverse_iterator(end()); }
        [[nodiscard]] const_reverse_iterator rbegin()  const noexcept { return const_reverse_iterator(end()); }
        [[nodiscard]] const_reverse_iterator crbegin() const noexcept { return const_reverse_iterator(end()); }
        [[nodiscard]] reverse_iterator       rend()          noexcept { return reverse_iterator(begin()); }
        [[nodiscard]] const_reverse_iterator rend()    const noexcept { return const_reverse_iterator(begin()); }
        [[nodiscard]] const_reverse_iterator crend()   const noexcept { return const_reverse_iterator(begin()); }

        // The items as a forward range of non-empty std::span objects
        [[nodiscard]] segment_range       segments()       noexcept { return make_segments<segment_range>(begin(), end()); }
        [[nodiscard]] const_segment_range segments() const noexcept { return make_segments<const_segment_range>(begin(), end()); }

    // ------------------------------------------------------------
    // Item access

        [[nodiscard]] reference operator[](const size_type idx) requires is_relocating
        {
            ASSERT(idx < size(), F_("auto_vector: index {} is out of range, size: {}", idx, size()));
            return storage.at_index(idx);
        }

        [[nodiscard]] const_reference operator[](const size_type idx) const requires is_relocating
        {
            ASSERT(idx < size(), F_("auto_vector: index {} is out of range, size: {}", idx, size()));
            return storage.at_index(idx);
        }

        [[nodiscard]] reference at(const size_type idx) requires is_relocating
        {
            check_index(idx);
            return storage.at_index(idx);
        }

        [[nodiscard]] const_reference at(const size_type idx) const requires is_relocating
        {
            check_index(idx);
            return storage.at_index(idx);
        }

        [[nodiscard]] reference front()
        {
            ASSERT(!empty(), "auto_vector: front() called on an empty container");
            return *begin();
        }

        [[nodiscard]] const_reference front() const
        {
            ASSERT(!empty(), "auto_vector: front() called on an empty container");
            return *begin();
        }

        [[nodiscard]] reference back()
        {
            ASSERT(!empty(), "auto_vector: back() called on an empty container");
            return storage.cur[-1];
        }

        [[nodiscard]] const_reference back() const
        {
            ASSERT(!empty(), "auto_vector: back() called on an empty container");
            return storage.cur[-1];
        }

    // ------------------------------------------------------------
    // Capacity

        [[nodiscard]] bool      empty()    const noexcept { return size() == 0; }
        [[nodiscard]] size_type size()     const noexcept { return storage.size(); }
        [[nodiscard]] size_type capacity() const noexcept { return storage.capacity(); }
        [[nodiscard]] size_type max_size() const noexcept { return auto_vector_detail::max_items(storage.alloc); }

        // Allocates as many pages as needed, none of them larger than PageBytes
        void reserve(const size_type count) { storage.reserve(count); }

        // Frees unused pages. Relocates items only if they do not fill a single page in relocating mode.
        void shrink_to_fit() noexcept { storage.shrink_to_fit(); }

    // ------------------------------------------------------------
    // Modifiers at the end

        template<class... Args>
        reference emplace_back(Args&&... args)
        {
            if (storage.cur == storage.page_end) [[unlikely]]
            {
                // The storage is up to date already. The assignments tell the new values to the compiler,
                // so that a loop can keep them in registers instead of reloading them for every item.
                const auto tail  = storage.emplace_slow(std::forward<Args>(args)...);
                storage.cur      = tail.cur;
                storage.page_end = tail.page_end;
                return tail.cur[-1];
            }

            traits::construct(storage.alloc, storage.cur, std::forward<Args>(args)...);
            return *storage.cur++;
        }

        void push_back(const T& value) { emplace_back(value); }
        void push_back(T&& value) { emplace_back(std::move(value)); }

        // The range must not refer to items of this container. If an exception is thrown, no items are added.
        template<auto_vector_detail::container_compatible_range<T> Range>
        void append_range(Range&& range)
        {
            if constexpr (std::ranges::sized_range<Range> || std::ranges::forward_range<Range>)
            {
                const auto count = static_cast<size_type>(std::ranges::distance(range));
                append_copy(std::ranges::begin(range), count);
            }
            else
            {
                const auto old_size = size();
                try
                {
                    for (auto&& item : range)
                        emplace_back(std::forward<decltype(item)>(item));
                }
                catch (...)
                {
                    storage.truncate(old_size);
                    throw;
                }
            }
        }

        // Does not free memory
        void pop_back()
        {
            ASSERT(!empty(), "auto_vector: pop_back() called on an empty container");
            storage.pop_back();
        }

        void resize(const size_type count)
        {
            if (const auto old_size = size(); count > old_size)
                append_default(count - old_size);
            else
                storage.truncate(count);
        }

        void resize(const size_type count, const T& value)
        {
            if (const auto old_size = size(); count > old_size)
            {
                const T copy(value); // The value may be an item of this container
                append_fill(count - old_size, copy);
            }
            else
            {
                storage.truncate(count);
            }
        }

        // Does not free memory
        void clear() noexcept { storage.truncate(0); }

    // ------------------------------------------------------------
    // Modifiers at any position

        template<class... Args>
        iterator emplace(const const_iterator pos, Args&&... args) requires is_relocating
        {
            const auto idx = pos - cbegin();
            emplace_back(std::forward<Args>(args)...);

            const auto target = begin() + idx;
            if (const auto last = end() - 1; target != last)
            {
                T item(std::move(*last));
                shift_up(target, last);
                *target = std::move(item);
            }
            return target;
        }

        iterator insert(const const_iterator pos, const T& value) requires is_relocating { return emplace(pos, value); }
        iterator insert(const const_iterator pos, T&& value) requires is_relocating { return emplace(pos, std::move(value)); }

        iterator insert(const const_iterator pos, const size_type count, const T& value) requires is_relocating
        {
            return insert_appended(pos, [&] { resize(size() + count, value); });
        }

        template<std::input_iterator Iterator>
        iterator insert(const const_iterator pos, Iterator first, Iterator last) requires is_relocating
        {
            return insert_range(pos, std::ranges::subrange(std::move(first), std::move(last)));
        }

        iterator insert(const const_iterator pos, const std::initializer_list<T> items) requires is_relocating
        {
            return insert_range(pos, items);
        }

        // The range must not refer to items of this container
        template<auto_vector_detail::container_compatible_range<T> Range>
        iterator insert_range(const const_iterator pos, Range&& range) requires is_relocating
        {
            return insert_appended(pos, [&] { append_range(std::forward<Range>(range)); });
        }

        iterator erase(const const_iterator pos) requires is_relocating
        {
            const auto idx = pos - cbegin();
            shift_down(begin() + idx, end() - 1);
            pop_back();
            return begin() + idx;
        }

        iterator erase(const const_iterator first, const const_iterator last) requires is_relocating
        {
            const auto idx = first - cbegin();
            if (first != last)
            {
                const auto count = static_cast<size_type>(last - first);
                std::move(begin() + (last - cbegin()), end(), begin() + idx);
                storage.truncate(size() - count);
            }
            return begin() + idx;
        }

    // ------------------------------------------------------------
    // Comparison

        [[nodiscard]] friend bool operator==(const auto_vector& lhs, const auto_vector& rhs)
            requires requires(const T& item) { { item == item } -> std::convertible_to<bool>; }
        {
            return lhs.size() == rhs.size() && std::equal(lhs.begin(), lhs.end(), rhs.begin());
        }

        [[nodiscard]] friend auto operator<=>(const auto_vector& lhs, const auto_vector& rhs)
            requires requires(const T& item) { { item < item } -> std::convertible_to<bool>; }
        {
            return std::lexicographical_compare_three_way(lhs.begin(), lhs.end(), rhs.begin(), rhs.end(),
                                                          auto_vector_detail::synth_three_way{});
        }

    private:
        template<class Segments, class Iterator>
        [[nodiscard]] static Segments make_segments(const Iterator first, const Iterator last) noexcept
        {
            using segment_iter = auto_vector_detail::segment_iterator<Iterator>;
            return Segments(segment_iter{first, last}, segment_iter{last, last});
        }

        void check_index(const size_type idx) const
        {
            if (idx >= size()) [[unlikely]]
                throw std::out_of_range(F_("auto_vector: index {} is out of range, size: {}", idx, size()));
        }

        // Appends count items, calling construct_run(slots, n) for each contiguous part of the new storage.
        // If an exception is thrown, no items are added.
        void append_runs(size_type count, auto construct_run)
        {
            if (count == 0)
                return;

            const auto old_size = size();
            storage.reserve_more(count);
            try
            {
                while (count != 0)
                {
                    const auto run = storage.free_run();
                    const auto n   = std::min(count, run.size());
                    construct_run(run.data(), n);
                    storage.commit(n);
                    count -= n;
                }
            }
            catch (...)
            {
                storage.truncate(old_size);
                throw;
            }
        }

        void append_default(const size_type count)
        {
            append_runs(count, [this](T* const dst, const size_type n)
                {
                    if constexpr (auto_vector_detail::has_custom_construct<Allocator, T>)
                        auto_vector_detail::construct_each(storage.alloc, dst, n,
                            [this](T* const slot) { traits::construct(storage.alloc, slot); });
                    else
                        std::uninitialized_value_construct_n(dst, n);
                });
        }

        void append_fill(const size_type count, const T& value)
        {
            append_runs(count, [this, &value](T* const dst, const size_type n)
                {
                    if constexpr (auto_vector_detail::has_custom_construct<Allocator, T, const T&>)
                        auto_vector_detail::construct_each(storage.alloc, dst, n,
                            [&](T* const slot) { traits::construct(storage.alloc, slot, value); });
                    else
                        std::uninitialized_fill_n(dst, n, value);
                });
        }

        template<class Iterator>
        void append_copy(Iterator first, const size_type count)
        {
            append_runs(count, [this, &first](T* const dst, const size_type n)
                {
                    if constexpr (auto_vector_detail::has_custom_construct<Allocator, T, std::iter_reference_t<Iterator>>)
                    {
                        auto_vector_detail::construct_each(storage.alloc, dst, n, [&](T* const slot)
                            {
                                traits::construct(storage.alloc, slot, *first);
                                ++first;
                            });
                    }
                    else
                    {
                        const auto distance = static_cast<std::iter_difference_t<Iterator>>(n);
                        first = std::ranges::uninitialized_copy_n(std::move(first), distance, dst, dst + n).in;
                    }
                });
        }

        void append_segments(const auto_vector& src)
        {
            storage.reserve(src.size());
            for (const auto segment : src.segments())
                append_range(segment);
        }

        // Takes the memory of the source if possible, otherwise moves its items one by one
        void take_items(auto_vector& src)
        {
            if constexpr (!traits::is_always_equal::value)
            {
                if (storage.alloc != src.storage.alloc)
                {
                    clear();
                    append_copy(std::move_iterator(src.begin()), src.size());
                    return;
                }
            }
            storage.release();
            storage.swap_items(src.storage);
        }

        // Moves the items in [pos, last) one position up. The item at last must have been moved from.
        void shift_up(const iterator pos, iterator last)
        {
            while (!pos.same_segment(last))
            {
                T* const page_begin = last.page_begin();
                std::move_backward(page_begin, last.cur, last.cur + 1);
                T& target = *page_begin;
                last -= (last.cur - page_begin) + 1; // Last item of the previous page
                target = std::move(*last);
            }
            std::move_backward(pos.cur, last.cur, last.cur + 1);
        }

        // Moves the items in (pos, last] one position down
        void shift_down(iterator pos, const iterator last)
        {
            while (!pos.same_segment(last))
            {
                T* const page_last = pos.segment_end() - 1;
                std::move(pos.cur + 1, page_last + 1, pos.cur);
                pos.next_segment();
                *page_last = std::move(*pos);
            }
            std::move(pos.cur + 1, last.cur + 1, pos.cur);
        }

        // Calls append(), then rotates the appended items to the given position
        iterator insert_appended(const const_iterator pos, auto append)
        {
            const auto idx      = pos - cbegin();
            const auto old_size = static_cast<difference_type>(size());
            append();
            std::rotate(begin() + idx, begin() + old_size, end());
            return begin() + idx;
        }

        storage_type storage;
    };

    template<std::input_iterator Iterator, class Allocator = std::allocator<std::iter_value_t<Iterator>>>
    auto_vector(Iterator, Iterator, Allocator = Allocator())
        -> auto_vector<std::iter_value_t<Iterator>, growth_mode::relocating, Allocator>;

    template<std::ranges::input_range Range, class Allocator = std::allocator<std::ranges::range_value_t<Range>>>
    auto_vector(std::from_range_t, Range&&, Allocator = Allocator())
        -> auto_vector<std::ranges::range_value_t<Range>, growth_mode::relocating, Allocator>;

    // Returns the number of erased items
    template<class T, class Allocator, std::size_t PageBytes, class Predicate>
    std::size_t erase_if(auto_vector<T, growth_mode::relocating, Allocator, PageBytes>& vec, Predicate pred)
    {
        const auto old_size = vec.size();
        vec.erase(std::remove_if(vec.begin(), vec.end(), std::ref(pred)), vec.end());
        return old_size - vec.size();
    }

    // Returns the number of erased items
    template<class T, class Allocator, std::size_t PageBytes, class U = T>
    std::size_t erase(auto_vector<T, growth_mode::relocating, Allocator, PageBytes>& vec, const U& value)
    {
        return erase_if(vec, [&value](const T& item) { return item == value; });
    }

} // namespace tagl
