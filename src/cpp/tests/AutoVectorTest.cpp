#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <map>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <new>
#include <numeric>
#include <random>
#include <ranges>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "AutoVector.hpp"

namespace
{

    using tagl::auto_vector;
    using tagl::growth_mode;
    using tagl::stable_auto_vector;

// ----------------------------------------------------------------
// Checked allocator

    // Bookkeeping of all checked allocations
    struct Heap
    {
        struct Block { std::size_t bytes; int allocatorId; };

        inline static std::map<const std::byte*, Block> blocks{};
        inline static std::size_t largestBlock = 0;
        inline static int         allocations  = 0;
        inline static int         failAfter    = -1; // Number of allocations until std::bad_alloc, negative: never
        inline static bool        corrupted    = false;

        static void Reset()
        {
            largestBlock = 0;
            allocations  = 0;
            failAfter    = -1;
            corrupted    = false;
        }

        static std::size_t LiveBytes()
        {
            std::size_t sum = 0;
            for (const auto& [ptr, block] : blocks)
                sum += block.bytes;
            return sum;
        }
    };

    // Surrounds every allocation with guard bytes, fills it with garbage, and verifies deallocations
    template<class T, bool Propagate = false>
    struct CheckedAllocator
    {
        using value_type                             = T;
        using propagate_on_container_copy_assignment = std::bool_constant<Propagate>;
        using propagate_on_container_move_assignment = std::bool_constant<Propagate>;
        using propagate_on_container_swap            = std::bool_constant<Propagate>;
        using is_always_equal                        = std::false_type;

        template<class U>
        struct rebind { using other = CheckedAllocator<U, Propagate>; };

        explicit CheckedAllocator(const int idIn = 0) : id{idIn} {}

        template<class U>
        CheckedAllocator(const CheckedAllocator<U, Propagate>& other) : id{other.id} {}

        static constexpr std::size_t    GuardSize = std::max<std::size_t>(64, alignof(T));
        static constexpr std::align_val_t Alignment{GuardSize};
        static constexpr auto           GuardByte = std::byte{0xAB};

        T* allocate(const std::size_t n)
        {
            if (Heap::failAfter == 0)
                throw std::bad_alloc{};
            if (Heap::failAfter > 0)
                --Heap::failAfter;

            const auto  bytes = n * sizeof(T);
            auto* const raw   = static_cast<std::byte*>(::operator new(bytes + 2 * GuardSize, Alignment));
            std::fill_n(raw, bytes + 2 * GuardSize, GuardByte);
            Heap::blocks[raw + GuardSize] = {bytes, id};
            Heap::largestBlock = std::max(Heap::largestBlock, bytes);
            ++Heap::allocations;
            return reinterpret_cast<T*>(raw + GuardSize);
        }

        void deallocate(T* const ptr, const std::size_t n) noexcept
        {
            auto* const data = reinterpret_cast<std::byte*>(ptr);
            const auto  it   = Heap::blocks.find(data);
            if (it == Heap::blocks.end() || it->second.bytes != n * sizeof(T) || it->second.allocatorId != id)
            {
                Heap::corrupted = true;
                return;
            }
            const auto intact = [](const std::byte b) { return b == GuardByte; };
            if (!std::all_of(data - GuardSize, data, intact)
                || !std::all_of(data + it->second.bytes, data + it->second.bytes + GuardSize, intact))
                Heap::corrupted = true;
            Heap::blocks.erase(it);
            ::operator delete(data - GuardSize, Alignment);
        }

        bool operator==(const CheckedAllocator&) const = default;

        int id;
    };

// ----------------------------------------------------------------
// Item types

    // Owns memory (for leak detection), knows its address (to detect bytewise copies),
    // and can throw when constructed or copied
    template<bool NothrowMove>
    struct Tracked
    {
        Tracked() : Tracked(0) {}
        Tracked(const int v) : value{v}, self{this} { MaybeThrow(); ++live; }
        Tracked(const Tracked& other) : value{other.Get()}, self{this} { MaybeThrow(); ++live; ++copies; }
        Tracked(Tracked&& other) noexcept(NothrowMove) : value{std::exchange(other.value, -1)}, self{this}
        {
            if constexpr (!NothrowMove)
                MaybeThrow();
            ++live;
            ++moves;
        }

        Tracked& operator=(const Tracked& other) { value = other.Get(); return *this; }
        Tracked& operator=(Tracked&& other) noexcept { value = std::exchange(other.value, -1); return *this; }

        ~Tracked()
        {
            if (self != this)
                broken = true;
            self = nullptr;
            --live;
        }

        int Get() const
        {
            if (self != this)
                broken = true;
            return value;
        }

        bool operator==(const Tracked& other) const { return Get() == other.Get(); }
        auto operator<=>(const Tracked& other) const { return Get() <=> other.Get(); }

        static void MaybeThrow()
        {
            if (throwAfter == 0)
                throw std::runtime_error{"Tracked"};
            if (throwAfter > 0)
                --throwAfter;
        }

        static void Reset()
        {
            copies = moves = 0;
            throwAfter = -1;
            broken = false;
        }

        int            value;
        const Tracked* self;

        inline static int  live       = 0;
        inline static int  copies     = 0;
        inline static int  moves      = 0;
        inline static int  throwAfter = -1; // Number of constructions until an exception, negative: never
        inline static bool broken     = false;
    };

    using Item         = Tracked<true>;
    using ThrowingItem = Tracked<false>;

    struct Immovable
    {
        explicit Immovable(const int v = 7) : value{v} {}
        Immovable(const Immovable&) = delete;
        Immovable& operator=(const Immovable&) = delete;
        int value;
    };

    // Counts its moves, but is declared to be trivially relocatable
    struct BytewiseRelocatable
    {
        explicit BytewiseRelocatable(const int v) : value{std::make_unique<int>(v)} {}
        BytewiseRelocatable(BytewiseRelocatable&& other) noexcept : value{std::move(other.value)} { ++moves; }

        std::unique_ptr<int> value;
        inline static int moves = 0;
    };

    // Resets the counters, and checks at the end that nothing has leaked
    struct LeakCheck
    {
        LeakCheck()
        {
            Heap::Reset();
            Item::Reset();
            ThrowingItem::Reset();
        }

        ~LeakCheck()
        {
            CHECK(Heap::blocks.empty());
            CHECK_FALSE(Heap::corrupted);
            CHECK(Item::live == 0);
            CHECK(ThrowingItem::live == 0);
            CHECK_FALSE(Item::broken);
            CHECK_FALSE(ThrowingItem::broken);
            Heap::blocks.clear();
        }
    };

// ----------------------------------------------------------------
// Containers with small pages

    constexpr std::size_t SmallPage = 256;

    template<class T, std::size_t PageBytes = SmallPage>
    using Relocating = auto_vector<T, growth_mode::relocating, CheckedAllocator<T>, PageBytes>;

    template<class T, std::size_t PageBytes = SmallPage>
    using Stable = auto_vector<T, growth_mode::stable, CheckedAllocator<T>, PageBytes>;

    // Makes sure that all ways to look at the container give the expected items
    template<class Vec>
    void RequireItems(const Vec& vec, const std::vector<int>& expected)
    {
        const auto value = [](const auto& item) -> int
        {
            if constexpr (requires { item.Get(); })
                return item.Get();
            else
                return static_cast<int>(item);
        };

        REQUIRE(vec.size() == expected.size());
        REQUIRE(vec.empty() == expected.empty());
        REQUIRE(vec.capacity() >= vec.size());

        std::vector<int> forward, backward, segmented;
        for (const auto& item : vec)
            forward.push_back(value(item));
        for (const auto& item : vec | std::views::reverse)
            backward.push_back(value(item));
        std::ranges::reverse(backward);
        for (const auto segment : vec.segments())
        {
            REQUIRE_FALSE(segment.empty());
            for (const auto& item : segment)
                segmented.push_back(value(item));
        }
        REQUIRE(forward == expected);
        REQUIRE(backward == expected);
        REQUIRE(segmented == expected);

        if (!expected.empty())
        {
            REQUIRE(value(vec.front()) == expected.front());
            REQUIRE(value(vec.back()) == expected.back());
        }

        if constexpr (requires { vec[0]; })
            for (std::size_t i = 0; i < expected.size(); ++i)
                if (value(vec[i]) != expected[i])
                    FAIL("Wrong item at index " << i);
    }

    std::vector<int> Iota(const std::size_t count, const int first = 0)
    {
        std::vector<int> result(count);
        std::ranges::iota(result, first);
        return result;
    }

// ----------------------------------------------------------------
// Static checks

    using DefaultVec = auto_vector<int>;
    using StableVec  = stable_auto_vector<int>;

    static_assert(std::random_access_iterator<DefaultVec::iterator>);
    static_assert(std::random_access_iterator<DefaultVec::const_iterator>);
    static_assert(!std::contiguous_iterator<DefaultVec::iterator>);
    static_assert(std::bidirectional_iterator<StableVec::iterator>);
    static_assert(std::bidirectional_iterator<StableVec::const_iterator>);
    static_assert(!std::random_access_iterator<StableVec::iterator>);

    static_assert(std::ranges::random_access_range<const DefaultVec> && std::ranges::common_range<const DefaultVec>);
    static_assert(std::ranges::bidirectional_range<const StableVec> && std::ranges::sized_range<const StableVec>);
    static_assert(std::ranges::forward_range<DefaultVec::segment_range> && std::ranges::view<DefaultVec::segment_range>);
    static_assert(std::ranges::forward_range<StableVec::const_segment_range>);

    static_assert(std::is_convertible_v<DefaultVec::iterator, DefaultVec::const_iterator>);
    static_assert(!std::is_convertible_v<DefaultVec::const_iterator, DefaultVec::iterator>);
    static_assert(std::is_convertible_v<StableVec::iterator, StableVec::const_iterator>);
    static_assert(!std::is_convertible_v<StableVec::const_iterator, StableVec::iterator>);
    static_assert(std::is_trivially_copyable_v<DefaultVec::iterator> && std::is_trivially_copyable_v<StableVec::iterator>);

    static_assert(std::is_nothrow_default_constructible_v<DefaultVec> && std::is_nothrow_default_constructible_v<StableVec>);
    static_assert(std::is_nothrow_move_constructible_v<DefaultVec> && std::is_nothrow_move_constructible_v<StableVec>);
    static_assert(std::is_nothrow_move_assignable_v<DefaultVec> && std::is_nothrow_move_assignable_v<StableVec>);
    static_assert(std::is_nothrow_swappable_v<DefaultVec> && std::is_nothrow_swappable_v<StableVec>);

    template<class Vec>
    concept HasIndexing = requires(Vec vec) { vec[0]; vec.at(0); };
    template<class Vec>
    concept HasInsertAndErase = requires(Vec vec) { vec.insert(vec.begin(), 1); vec.erase(vec.begin()); };

    static_assert(HasIndexing<DefaultVec> && HasInsertAndErase<DefaultVec>);
    static_assert(!HasIndexing<StableVec> && !HasInsertAndErase<StableVec>);

    // The item type can be incomplete, and contain the container itself
    struct RelocatingTree
    {
        auto_vector<RelocatingTree> children;
        bool operator==(const RelocatingTree&) const = default;
    };
    struct StableTree
    {
        stable_auto_vector<StableTree> children;
        bool operator==(const StableTree&) const = default;
    };
    static_assert(std::is_copy_constructible_v<RelocatingTree> && std::is_copy_constructible_v<StableTree>);

} // namespace

template<>
struct tagl::is_trivially_relocatable<BytewiseRelocatable> : std::true_type {};

// ----------------------------------------------------------------
// Both modes

#define BOTH_MODES(T) (Relocating<T>), (Stable<T>)

TEMPLATE_TEST_CASE("auto_vector is empty by default", "[auto_vector]", BOTH_MODES(int))
{
    const LeakCheck check;
    TestType vec;
    RequireItems(vec, {});
    REQUIRE(vec.capacity() == 0);
    REQUIRE(vec.begin() == vec.end());

    vec.clear();
    vec.shrink_to_fit();
    vec.reserve(0);
    vec.resize(0);
    TestType copy{vec};
    TestType moved{std::move(vec)};
    vec = copy;
    vec = std::move(moved);
    RequireItems(vec, {});
    REQUIRE(Heap::allocations == 0);
}

TEMPLATE_TEST_CASE("auto_vector is correct at every size", "[auto_vector]",
    BOTH_MODES(char), BOTH_MODES(int), BOTH_MODES(Item), BOTH_MODES(ThrowingItem),
    (Relocating<int, 1>), (Stable<int, 1>), (Relocating<int, 4>), (Stable<int, 48>))
{
    const LeakCheck check;
    TestType vec;
    std::vector<int> expected;
    for (int i = 0; i < 100; ++i)
    {
        const auto* const added = &vec.emplace_back(static_cast<typename TestType::value_type>(i));
        REQUIRE(added == &vec.back());
        expected.push_back(i);
        RequireItems(vec, expected);
    }
    while (!expected.empty())
    {
        vec.pop_back();
        expected.pop_back();
        RequireItems(vec, expected);
    }
}

TEMPLATE_TEST_CASE("auto_vector can be constructed and assigned from different sources", "[auto_vector]",
    BOTH_MODES(int), BOTH_MODES(Item))
{
    const LeakCheck check;
    using T = typename TestType::value_type;

    for (const std::size_t n : {0, 1, 16, 63, 64, 65, 128, 300})
    {
        const auto ints = Iota(n);
        RequireItems(TestType(n), std::vector<int>(n, 0));
        RequireItems(TestType(n, T{5}), std::vector<int>(n, 5));
        RequireItems(TestType(ints.begin(), ints.end()), ints);
        RequireItems(TestType(std::from_range, ints), ints);

        // Input range of unknown size
        std::stringstream stream;
        for (const int i : ints)
            stream << i << ' ';
        RequireItems(TestType(std::from_range, std::views::istream<int>(stream)), ints);

        TestType vec{T{1}, T{2}, T{3}};
        RequireItems(vec, {1, 2, 3});
        vec.assign(ints.begin(), ints.end());
        RequireItems(vec, ints);
        vec.assign(n, T{4});
        RequireItems(vec, std::vector<int>(n, 4));
        vec = {T{8}, T{9}};
        RequireItems(vec, {8, 9});
        vec.assign(n, vec.back());
        RequireItems(vec, std::vector<int>(n, 9));
        vec.append_range(ints);
        REQUIRE(vec.size() == 2 * n);
    }
}

TEMPLATE_TEST_CASE("auto_vector can be copied, moved and swapped", "[auto_vector]", BOTH_MODES(int), BOTH_MODES(Item))
{
    const LeakCheck check;

    for (const std::size_t n : {0, 1, 5, 64, 200})
    {
        const auto ints = Iota(n);
        TestType source(std::from_range, ints);

        const TestType copy{source};
        RequireItems(copy, ints);
        REQUIRE(copy == source);

        TestType assigned(10);
        assigned = source;
        RequireItems(assigned, ints);
        assigned = *&assigned;
        RequireItems(assigned, ints);

        // Moving keeps iterators and pointers to items
        const auto  it   = source.begin();
        const auto* item = n ? &source.back() : nullptr;
        const auto  allocations = Heap::allocations;
        TestType moved{std::move(source)};
        RequireItems(moved, ints);
        RequireItems(source, {});
        assigned = std::move(moved);
        RequireItems(assigned, ints);
        REQUIRE(Heap::allocations == allocations);
        if (n)
        {
            REQUIRE(it == assigned.begin());
            REQUIRE(static_cast<std::size_t>(std::distance(it, assigned.begin())) == 0);
            REQUIRE(item == &assigned.back());
        }

        TestType other(3);
        swap(assigned, other);
        RequireItems(other, ints);
        RequireItems(assigned, {0, 0, 0});

        // A moved-from container is reusable
        source.emplace_back(1);
        RequireItems(source, {1});
    }
}

TEMPLATE_TEST_CASE("auto_vector respects unequal allocators", "[auto_vector]",
    (std::integral_constant<growth_mode, growth_mode::relocating>),
    (std::integral_constant<growth_mode, growth_mode::stable>))
{
    const LeakCheck check;
    const auto ints = Iota(150);

    SECTION("Without propagation, items are moved one by one")
    {
        using Alloc = CheckedAllocator<Item, false>;
        using Vec   = auto_vector<Item, TestType::value, Alloc, SmallPage>;
        Vec source(std::from_range, ints, Alloc{1});
        Vec target(10, Item{5}, Alloc{2});
        target = std::move(source);
        RequireItems(target, ints);
        REQUIRE(target.get_allocator().id == 2);
        REQUIRE(Item::moves >= 150);

        const Vec constructed(std::move(target), Alloc{3});
        RequireItems(constructed, ints);
        REQUIRE(constructed.get_allocator().id == 3);

        target = constructed;
        RequireItems(target, ints);
        REQUIRE(target.get_allocator().id == 2);
    }

    SECTION("With propagation, the allocator follows the items")
    {
        using Alloc = CheckedAllocator<Item, true>;
        using Vec   = auto_vector<Item, TestType::value, Alloc, SmallPage>;
        Vec source(std::from_range, ints, Alloc{1});
        Vec target(10, Item{5}, Alloc{2});
        swap(source, target);
        REQUIRE(source.get_allocator().id == 2);
        source = target;
        REQUIRE(source.get_allocator().id == 1);
        RequireItems(source, ints);
        Vec third(Alloc{3});
        third = std::move(source);
        REQUIRE(third.get_allocator().id == 1);
        RequireItems(third, ints);
    }
}

TEMPLATE_TEST_CASE("auto_vector reuses its memory", "[auto_vector]", BOTH_MODES(int), BOTH_MODES(Item))
{
    const LeakCheck check;
    TestType vec(std::from_range, Iota(300));

    SECTION("clear and pop_back keep the memory")
    {
        const auto allocations = Heap::allocations;
        const auto capacity    = vec.capacity();
        for (int round = 0; round < 3; ++round)
        {
            vec.clear();
            RequireItems(vec, {});
            REQUIRE(vec.capacity() == capacity);
            vec.append_range(Iota(300));
            RequireItems(vec, Iota(300));
            while (!vec.empty())
                vec.pop_back();
            for (const int i : Iota(300))
                vec.emplace_back(i);
            RequireItems(vec, Iota(300));
        }
        REQUIRE(Heap::allocations == allocations);
    }

    SECTION("reserve prevents allocations")
    {
        vec.reserve(1000);
        REQUIRE(vec.capacity() >= 1000);
        RequireItems(vec, Iota(300));
        const auto allocations = Heap::allocations;
        for (int i = 300; i < 1000; ++i)
            vec.emplace_back(i);
        RequireItems(vec, Iota(1000));
        REQUIRE(Heap::allocations == allocations);
    }

    SECTION("shrink_to_fit frees unused memory")
    {
        const auto liveBytes = Heap::LiveBytes();
        vec.reserve(1000);
        vec.shrink_to_fit();
        RequireItems(vec, Iota(300));
        REQUIRE(Heap::LiveBytes() <= liveBytes + 1000); // The page table does not shrink
        vec.append_range(Iota(200, 300));
        RequireItems(vec, Iota(500));
        vec.resize(1);
        vec.shrink_to_fit();
        RequireItems(vec, {0});
        vec.clear();
        vec.shrink_to_fit();
        REQUIRE(vec.capacity() == 0);
        REQUIRE(Heap::blocks.empty());
    }

    SECTION("resize adds and removes items")
    {
        vec.resize(100);
        RequireItems(vec, Iota(100));
        vec.resize(102);
        auto expected = Iota(100);
        expected.resize(102, 0);
        RequireItems(vec, expected);
        vec.resize(500, vec.front());
        expected.resize(500, 0);
        RequireItems(vec, expected);
    }
}

TEMPLATE_TEST_CASE("auto_vector accepts its own items as arguments while growing", "[auto_vector]",
    BOTH_MODES(Item), BOTH_MODES(ThrowingItem))
{
    const LeakCheck check;
    TestType vec;
    vec.emplace_back(42);
    for (int i = 0; i < 200; ++i)
        vec.push_back(vec.front());
    RequireItems(vec, std::vector<int>(201, 42));

    // Start with different sizes, because relocating mode moves the items only while there are few of them
    for (const int size : {1, 2, 4, 8, 50})
    {
        TestType resized(static_cast<std::size_t>(size), 42);
        resized.shrink_to_fit();
        resized.resize(1000, resized.front());
        RequireItems(resized, std::vector<int>(1000, 42));

        if constexpr (HasInsertAndErase<TestType>)
        {
            TestType inserted(static_cast<std::size_t>(size), 42);
            inserted.shrink_to_fit();
            inserted.insert(inserted.begin(), 100, inserted.back());
            RequireItems(inserted, std::vector<int>(static_cast<std::size_t>(size) + 100, 42));
        }
    }
}

TEMPLATE_TEST_CASE("auto_vector survives exceptions", "[auto_vector]", BOTH_MODES(Item), BOTH_MODES(ThrowingItem))
{
    const LeakCheck check;
    using T = typename TestType::value_type;

    SECTION("emplace_back has no effect if a constructor throws")
    {
        TestType vec;
        int failures = 0;
        for (int i = 0; i < 150; ++i)
        {
            // Let every construction fail that is involved in adding the next item
            for (int steps = 0;; ++steps)
            {
                T::throwAfter = steps;
                try { vec.emplace_back(i); T::throwAfter = -1; break; }
                catch (const std::runtime_error&) { T::throwAfter = -1; ++failures; }
                RequireItems(vec, Iota(i));
            }
        }
        RequireItems(vec, Iota(150));
        REQUIRE(failures >= 150);
    }

    SECTION("emplace_back has no effect if an allocation fails")
    {
        TestType vec;
        int failures = 0;
        for (int i = 0; i < 400; ++i)
        {
            for (int steps = 0;; ++steps)
            {
                Heap::failAfter = steps;
                try { vec.emplace_back(i); Heap::failAfter = -1; break; }
                catch (const std::bad_alloc&) { Heap::failAfter = -1; ++failures; }
                RequireItems(vec, Iota(i));
            }
        }
        RequireItems(vec, Iota(400));
        REQUIRE(failures >= 10); // Proves that growth was hit
    }

    SECTION("reserve and shrink_to_fit keep the items")
    {
        TestType vec(std::from_range, Iota(5));
        const auto attempt = [&](int& counter, auto operation)
        {
            for (int steps = 0; steps < 8; ++steps)
            {
                counter = steps;
                try { operation(); } catch (const std::exception&) {}
                counter = -1;
                RequireItems(vec, Iota(5));
            }
        };
        attempt(T::throwAfter, [&] { vec.reserve(8); });
        attempt(T::throwAfter, [&] { vec.shrink_to_fit(); });
        vec.reserve(8);
        attempt(Heap::failAfter, [&] { vec.shrink_to_fit(); });
        attempt(Heap::failAfter, [&] { vec.reserve(300); });
        REQUIRE(vec.capacity() >= 300);
    }

    SECTION("An input range that throws adds nothing")
    {
        TestType vec(std::from_range, Iota(20));
        std::stringstream stream;
        for (int i = 0; i < 200; ++i)
            stream << i << ' ';
        T::throwAfter = 100;
        REQUIRE_THROWS_AS(vec.append_range(std::views::istream<int>(stream)), std::runtime_error);
        T::throwAfter = -1;
        RequireItems(vec, Iota(20));
    }

    SECTION("insert and erase leave a valid container")
    {
        if constexpr (HasInsertAndErase<TestType>)
        {
            for (int steps = 0; steps < 60; ++steps)
            {
                TestType vec(std::from_range, Iota(50));
                const auto attempt = [&](auto operation)
                {
                    T::throwAfter = steps;
                    try { operation(); } catch (const std::runtime_error&) {}
                    T::throwAfter = -1;
                    REQUIRE(static_cast<std::size_t>(std::ranges::distance(vec)) == vec.size());
                };
                attempt([&] { vec.emplace(vec.begin() + 10, 1); });
                attempt([&] { vec.insert_range(vec.begin() + 10, Iota(40)); });
                attempt([&] { vec.erase(vec.begin() + 5); });
                attempt([&] { vec.erase(vec.begin() + 5, vec.begin() + 20); });
                vec.clear();
                vec.emplace_back(1);
                RequireItems(vec, {1});
            }
        }
    }

    SECTION("Bulk operations keep the original items")
    {
        TestType vec(std::from_range, Iota(20));
        const auto more = Iota(200, 20);
        for (const int steps : {0, 1, 50, 199})
        {
            const auto attempt = [&](auto operation)
            {
                TestType target{vec};
                T::throwAfter = steps;
                REQUIRE_THROWS_AS(operation(target), std::runtime_error);
                T::throwAfter = -1;
                RequireItems(target, Iota(20));
            };
            attempt([&](TestType& target) { target.append_range(more); });
            attempt([&](TestType& target) { target.resize(250); });
        }
        for (int steps = 0; steps < 4; ++steps)
        {
            Heap::failAfter = steps;
            try { vec.reserve(2000); } catch (const std::bad_alloc&) {}
            Heap::failAfter = -1;
            RequireItems(vec, Iota(20));
        }
    }

    SECTION("Constructors do not leak")
    {
        const TestType vec(std::from_range, Iota(200));
        T::throwAfter = 150;
        REQUIRE_THROWS_AS(TestType(vec), std::runtime_error);
        T::throwAfter = 150;
        REQUIRE_THROWS_AS(TestType(200), std::runtime_error);
        T::throwAfter = -1;
    }

    SECTION("Impossible sizes are rejected")
    {
        TestType vec(3);
        REQUIRE_THROWS_AS(vec.reserve(vec.max_size() + 1), std::length_error);
        REQUIRE_THROWS_AS(vec.resize(vec.max_size() + 1), std::length_error);
        REQUIRE(vec.size() == 3);
    }
}

TEMPLATE_TEST_CASE("auto_vector provides the usual iterators and accessors", "[auto_vector]", BOTH_MODES(int), BOTH_MODES(Item))
{
    const LeakCheck check;
    using T = typename TestType::value_type;

    const auto ints = Iota(150);
    TestType vec;
    vec.assign_range(ints);
    const auto& constVec = vec;

    const std::vector<T> expected(ints.begin(), ints.end());
    REQUIRE(std::equal(vec.cbegin(), vec.cend(), expected.begin(), expected.end()));
    REQUIRE(std::equal(constVec.begin(), constVec.end(), expected.begin(), expected.end()));
    REQUIRE(std::equal(vec.rbegin(), vec.rend(), expected.rbegin(), expected.rend()));
    REQUIRE(std::equal(constVec.rbegin(), constVec.rend(), expected.rbegin(), expected.rend()));
    REQUIRE(std::equal(vec.crbegin(), vec.crend(), expected.rbegin(), expected.rend()));

    // Mutable and const iterators can be compared
    REQUIRE(vec.begin() == vec.cbegin());
    REQUIRE(vec.cend() == vec.end());
    REQUIRE(vec.begin() != vec.cend());

    // Postfix operators return the original position, also at the boundary of pages
    auto it = vec.begin();
    for (const int i : ints)
        REQUIRE(*it++ == T{i});
    REQUIRE(it == vec.end());
    for (const int i : ints | std::views::reverse)
    {
        const auto old = it--;
        REQUIRE(std::next(it) == old);
        REQUIRE(*it == T{i});
    }
    REQUIRE(it.operator->() == &vec.front());

    // Items can be modified in every way
    vec.front() = T{1000};
    vec.back()  = T{2000};
    *std::next(vec.begin()) = T{3000};
    REQUIRE(constVec.front() == T{1000});
    REQUIRE(constVec.back() == T{2000});
    REQUIRE(*std::next(constVec.begin()) == T{3000});
    for (const auto segment : vec.segments())
        std::ranges::fill(segment, T{7});
    RequireItems(vec, std::vector<int>(150, 7));

    // Self-assignment and member swap
    auto& self = vec;
    vec = std::move(self);
    RequireItems(vec, std::vector<int>(150, 7));
    TestType other(std::from_range, ints);
    const auto first = other.begin();
    vec.swap(other);
    RequireItems(vec, ints);
    RequireItems(other, std::vector<int>(150, 7));
    REQUIRE(first == vec.begin());
}

TEMPLATE_TEST_CASE("auto_vector can contain itself", "[auto_vector]", RelocatingTree, StableTree)
{
    TestType root;
    for (int i = 0; i < 40; ++i)
        root.children.emplace_back().children.resize(static_cast<std::size_t>(i));
    const TestType copy{root};
    REQUIRE(copy == root);
    root.children.back().children.pop_back();
    REQUIRE(copy != root);
}

TEMPLATE_TEST_CASE("auto_vector can be compared", "[auto_vector]", BOTH_MODES(int), BOTH_MODES(Item))
{
    const TestType a{1, 2, 3}, b{1, 2, 4}, c{1, 2};
    REQUIRE(a == TestType{1, 2, 3});
    REQUIRE(a != b);
    REQUIRE(a != c);
    REQUIRE(a < b);
    REQUIRE(c < a);
    REQUIRE((b <=> a) == std::strong_ordering::greater);
}

TEMPLATE_TEST_CASE("auto_vector supports over-aligned and huge items", "[auto_vector]",
    (std::integral_constant<growth_mode, growth_mode::relocating>),
    (std::integral_constant<growth_mode, growth_mode::stable>))
{
    const LeakCheck check;

    struct alignas(128) Aligned { int value; };
    struct Huge { int value; char padding[1000]; };

    const auto run = [](auto vec)
    {
        for (int i = 0; i < 50; ++i)
        {
            auto& item = vec.emplace_back();
            item.value = i;
            REQUIRE(reinterpret_cast<std::uintptr_t>(&item) % alignof(decltype(vec.front())) == 0);
        }
        int i = 0;
        for (const auto& item : vec)
        {
            REQUIRE(reinterpret_cast<std::uintptr_t>(&item) % alignof(decltype(vec.front())) == 0);
            REQUIRE(item.value == i++);
        }
        REQUIRE(i == 50);
    };

    run(auto_vector<Aligned, TestType::value, CheckedAllocator<Aligned>, 1024>{});
    run(auto_vector<Aligned, TestType::value, std::allocator<Aligned>, 1024>{});
    run(auto_vector<Huge, TestType::value, CheckedAllocator<Huge>, SmallPage>{});
}

TEMPLATE_TEST_CASE("auto_vector supports move-only items and custom construction", "[auto_vector]",
    (std::integral_constant<growth_mode, growth_mode::relocating>),
    (std::integral_constant<growth_mode, growth_mode::stable>))
{
    SECTION("Move-only items")
    {
        auto_vector<std::unique_ptr<int>, TestType::value, std::allocator<std::unique_ptr<int>>, SmallPage> vec;
        for (int i = 0; i < 100; ++i)
            vec.push_back(std::make_unique<int>(i));
        const auto moved = std::move(vec);
        int i = 0;
        for (const auto& item : moved)
            REQUIRE(*item == i++);
    }

    SECTION("Allocators that construct the items are used for that")
    {
        std::pmr::monotonic_buffer_resource resource;
        using Alloc = std::pmr::polymorphic_allocator<std::pmr::string>;
        auto_vector<std::pmr::string, TestType::value, Alloc, SmallPage> vec{Alloc{&resource}};
        for (int i = 0; i < 50; ++i)
            vec.emplace_back("some text");
        vec.append_range(std::array{"other text"});
        vec.resize(100);
        for (const auto& item : vec)
            REQUIRE(item.get_allocator().resource() == &resource);
    }
}

// ----------------------------------------------------------------
// Growth

TEST_CASE("auto_vector in relocating mode doubles up to a full page", "[auto_vector]")
{
    const LeakCheck check;
    auto_vector<int, growth_mode::relocating, CheckedAllocator<int>> vec; // Default page size

    std::vector<std::size_t> capacities;
    for (int i = 0; i < 100'000; ++i)
    {
        vec.push_back(i);
        if (capacities.empty() || capacities.back() != vec.capacity())
            capacities.push_back(vec.capacity());
    }

    const std::size_t page = tagl::default_page_bytes / sizeof(int);
    REQUIRE(capacities == std::vector<std::size_t>{
        16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384,
        page, 2 * page, 3 * page, 4 * page});
    REQUIRE(Heap::largestBlock == tagl::default_page_bytes);
    vec.reserve(1'000'000);
    REQUIRE(Heap::largestBlock == tagl::default_page_bytes);
    RequireItems(vec, Iota(100'000));
}

TEST_CASE("auto_vector in stable mode adds pages of the current capacity", "[auto_vector]")
{
    const LeakCheck check;
    auto_vector<int, growth_mode::stable, CheckedAllocator<int>> vec; // Default page size

    std::vector<std::size_t> pages;
    std::size_t capacity = 0;
    for (int i = 0; i < 150'000; ++i)
    {
        vec.push_back(i);
        if (vec.capacity() != capacity)
            pages.push_back(vec.capacity() - std::exchange(capacity, vec.capacity()));
    }

    const std::size_t page = (tagl::default_page_bytes - 32) / sizeof(int);
    REQUIRE(pages == std::vector<std::size_t>{
        16, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, page, page, page, page});
    vec.reserve(1'000'000);
    REQUIRE(Heap::largestBlock <= tagl::default_page_bytes);
    RequireItems(vec, Iota(150'000));
}

TEST_CASE("auto_vector in relocating mode stops moving items after the first full page", "[auto_vector]")
{
    const LeakCheck check;
    Relocating<Item> vec;
    while (vec.capacity() < SmallPage / sizeof(Item))
        vec.emplace_back(0);

    Item::Reset();
    const auto* const first = &vec.front();
    for (int i = 0; i < 1000; ++i)
        vec.emplace_back(i);
    REQUIRE(first == &vec.front());
    REQUIRE(Item::moves == 0);
    REQUIRE(Item::copies == 0);
}

TEST_CASE("auto_vector in relocating mode copies items only if moving could throw", "[auto_vector]")
{
    const LeakCheck check;
    Relocating<Item> movable;
    Relocating<ThrowingItem> copyable;
    for (int i = 0; i < 16; ++i)
    {
        movable.emplace_back(i);
        copyable.emplace_back(i);
    }
    REQUIRE(Item::copies == 0);
    REQUIRE(Item::moves > 0);
    REQUIRE(ThrowingItem::copies > 0);
    REQUIRE(ThrowingItem::moves == 0);
}

TEST_CASE("auto_vector relocates bytewise if the item type allows it", "[auto_vector]")
{
    const LeakCheck check;
    BytewiseRelocatable::moves = 0;
    Relocating<BytewiseRelocatable> vec;
    for (int i = 0; i < 100; ++i)
        vec.emplace_back(i);
    vec.shrink_to_fit();
    REQUIRE(BytewiseRelocatable::moves == 0);
    for (int i = 0; i < 100; ++i)
        REQUIRE(*vec[i].value == i);
}

TEST_CASE("auto_vector in stable mode never moves items", "[auto_vector]")
{
    const LeakCheck check;

    SECTION("Pointers and iterators stay valid")
    {
        Stable<Item> vec;
        std::vector<const Item*> pointers;
        std::vector<Stable<Item>::iterator> iterators;
        for (int i = 0; i < 500; ++i)
        {
            pointers.push_back(&vec.emplace_back(i));
            iterators.push_back(std::prev(vec.end()));
        }
        vec.reserve(1000);
        vec.shrink_to_fit();
        for (int i = 0; i < 500; ++i)
        {
            REQUIRE(pointers[i]->Get() == i);
            REQUIRE(&*iterators[i] == pointers[i]);
            if (i > 0)
                REQUIRE(++iterators[i - 1] == iterators[i]);
        }
        REQUIRE(Item::moves == 0);
        REQUIRE(Item::copies == 0);
    }

    SECTION("Items can be immovable")
    {
        Stable<Immovable> vec;
        for (int i = 0; i < 200; ++i)
            vec.emplace_back(i);
        vec.resize(250);
        auto moved = std::move(vec);
        swap(vec, moved);
        REQUIRE(vec.size() == 250);
        REQUIRE(vec.front().value == 0);
        REQUIRE(vec.back().value == 7);

        stable_auto_vector<std::mutex> mutexes(100);
        const std::scoped_lock lock{mutexes.front(), mutexes.back()};
    }
}

// ----------------------------------------------------------------
// Random access

TEST_CASE("auto_vector iterators in relocating mode support arithmetic", "[auto_vector]")
{
    const LeakCheck check;
    for (const int size : {0, 1, 15, 16, 63, 64, 65, 128, 200})
    {
        for (const bool reserved : {false, true})
        {
            Relocating<int> vec(std::from_range, Iota(size));
            if (reserved)
                vec.reserve(500);

            for (int i = 0; i <= size; ++i)
            {
                const auto a = vec.begin() + i;
                for (int j = 0; j <= size; ++j)
                {
                    const auto b = a + (j - i);
                    const bool consistent = b - a == j - i && b - vec.begin() == j && vec.end() - b == size - j
                        && (a <=> b) == (i <=> j) && (a == b) == (i == j)
                        && (j == size ? b == vec.end() : *b == j && a[j - i] == j);
                    if (!consistent)
                        FAIL("size " << size << ", from " << i << " to " << j);
                }
            }
        }
    }
}

TEST_CASE("auto_vector::at checks the index", "[auto_vector]")
{
    const LeakCheck check;
    Relocating<int> vec(std::from_range, Iota(70));
    REQUIRE(vec.at(69) == 69);
    REQUIRE_THROWS_AS(vec.at(70), std::out_of_range);
    REQUIRE(&std::as_const(vec).at(69) == &vec.at(69));
    REQUIRE_THROWS_AS(std::as_const(vec).at(1000), std::out_of_range);
    REQUIRE_THROWS_AS(Relocating<int>{}.at(0), std::out_of_range);
}

TEST_CASE("auto_vector supports every form of insertion", "[auto_vector]")
{
    const LeakCheck check;
    Relocating<Item> vec(std::from_range, Iota(100));
    auto expected = Iota(100);

    // At the beginning, at the boundaries of pages, and at the end
    for (const int pos : {0, 15, 16, 17, 50, 100})
    {
        const Item lvalue{-2};
        const std::vector source{-4, -5};
        std::stringstream stream{"-8 -9"};

        const auto it = vec.emplace(vec.begin() + pos, -1);
        REQUIRE(it == vec.begin() + pos);
        REQUIRE(it->Get() == -1);
        vec.insert(vec.cbegin() + pos, lvalue);
        vec.insert(vec.cbegin() + pos, Item{-3});
        vec.insert(vec.cbegin() + pos, source.begin(), source.end());
        vec.insert(vec.cbegin() + pos, {Item{-6}, Item{-7}});
        vec.insert_range(vec.cbegin() + pos, std::views::istream<int>(stream));
        vec.insert(vec.cbegin() + pos, 0, lvalue);
        vec.insert(vec.cbegin() + pos, source.end(), source.end());

        expected.insert_range(expected.begin() + pos, std::array{-8, -9, -6, -7, -4, -5, -3, -2, -1});
        RequireItems(vec, expected);
    }
}

TEST_CASE("auto_vector works with standard algorithms", "[auto_vector]")
{
    const LeakCheck check;
    Relocating<int> vec(std::from_range, Iota(500));
    std::ranges::shuffle(vec, std::mt19937{1});
    std::ranges::sort(vec);
    RequireItems(vec, Iota(500));
    REQUIRE(std::ranges::lower_bound(vec, 321) - vec.begin() == 321);

    REQUIRE(erase_if(vec, [](const int i) { return i % 2 == 1; }) == 250);
    REQUIRE(erase(vec, 0) == 1);
    REQUIRE(vec.size() == 249);
    REQUIRE(vec[100] == 202);

    const std::vector source{3, 4};
    const auto_vector fromIterators(source.begin(), source.end());
    const auto_vector fromRange(std::from_range, source);
    const auto_vector fromList{3, 4};
    static_assert(std::is_same_v<decltype(fromIterators), const auto_vector<int>>);
    REQUIRE((fromIterators == fromRange && fromRange == fromList));
}

TEMPLATE_TEST_CASE("auto_vector behaves like std::vector", "[auto_vector]",
    BOTH_MODES(int), BOTH_MODES(Item), BOTH_MODES(ThrowingItem), (Relocating<int, 1>), (Stable<int, 1>), (Relocating<Item, 48>))
{
    const LeakCheck check;
    using T = typename TestType::value_type;

    std::mt19937 rng{12345};
    const auto random = [&rng](const std::size_t max) { return static_cast<int>(rng() % (max + 1)); };

    TestType vec;
    std::vector<int> model;

    for (int step = 0; step < 6000; ++step)
    {
        const int  value = random(1'000'000);
        const auto count = random(random(20) == 0 ? 200 : 8);
        const auto pos   = random(model.size());

        switch (random(HasInsertAndErase<TestType> ? 15 : 9))
        {
        case 0: case 1:
            vec.emplace_back(value);
            model.push_back(value);
            break;
        case 2:
            if (!model.empty())
            {
                vec.pop_back();
                model.pop_back();
            }
            break;
        case 3:
            vec.append_range(Iota(count, value));
            model.append_range(Iota(count, value));
            break;
        case 4:
            vec.resize(pos);
            model.resize(pos);
            break;
        case 5:
            vec.resize(model.size() + count, T{value});
            model.resize(model.size() + count, value);
            break;
        case 6:
            vec.shrink_to_fit();
            break;
        case 7:
            vec.reserve(model.size() + count);
            break;
        case 8:
            if (random(10) == 0)
            {
                vec.clear();
                model.clear();
            }
            break;
        case 9:
        {
            TestType copy{vec};
            vec = std::move(copy);
            break;
        }
        default:
            if constexpr (HasInsertAndErase<TestType>)
            {
                const auto it   = vec.begin() + pos;
                auto       last = pos + count;

                // The result is a parameter, so that the modification is complete before begin() is called
                const auto requireAtPos = [&](const auto result) { REQUIRE(result == vec.begin() + pos); };

                switch (random(5))
                {
                case 0:
                    requireAtPos(vec.insert(it, T{value}));
                    model.insert(model.begin() + pos, value);
                    break;
                case 1:
                    if (!model.empty())
                    {
                        const auto source = random(model.size() - 1);
                        vec.insert(it, vec[source]);
                        model.insert(model.begin() + pos, int{model[source]});
                    }
                    break;
                case 2:
                    requireAtPos(vec.insert(it, count, T{value}));
                    model.insert(model.begin() + pos, count, value);
                    break;
                case 3:
                    requireAtPos(vec.insert_range(it, Iota(count, value)));
                    model.insert_range(model.begin() + pos, Iota(count, value));
                    break;
                case 4:
                    if (pos < static_cast<int>(model.size()))
                    {
                        requireAtPos(vec.erase(it));
                        model.erase(model.begin() + pos);
                    }
                    break;
                case 5:
                    last = std::min(last, static_cast<int>(model.size()));
                    requireAtPos(vec.erase(it, vec.begin() + last));
                    model.erase(model.begin() + pos, model.begin() + last);
                    break;
                }
            }
        }
        RequireItems(vec, model);
    }
}
