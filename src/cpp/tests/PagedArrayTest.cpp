#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "PagedArray.hpp"

namespace
{

    // Counts its live instances and relocations. Together with the std::allocator specialization below,
    // it also counts page buffers: every page allocates exactly one buffer.
    struct Tracked
    {
        explicit Tracked(const int v) : value{v} { ++liveObjects; }
        Tracked(const Tracked& other) : value{other.value} { ++liveObjects; ++relocations; }
        Tracked(Tracked&& other) noexcept : value{other.value} { ++liveObjects; ++relocations; }
        Tracked& operator=(const Tracked&) = delete;
        ~Tracked() { --liveObjects; }

        static void ResetCounters()
        {
            liveObjects = relocations = livePages = 0;
        }

        int value;

        inline static int liveObjects = 0;
        inline static int relocations = 0;
        inline static int livePages   = 0;
    };

} // namespace

template<>
struct std::allocator<Tracked>
{
    using value_type = Tracked;

    allocator() = default;

    template<class U>
    constexpr allocator(const std::allocator<U>&) noexcept {}

    Tracked* allocate(const std::size_t n)
    {
        auto* const ptr = static_cast<Tracked*>(::operator new(n * sizeof(Tracked)));
        ++Tracked::livePages;
        return ptr;
    }

    void deallocate(Tracked* const ptr, std::size_t) noexcept
    {
        --Tracked::livePages;
        ::operator delete(ptr);
    }

    bool operator==(const allocator&) const = default;
};

namespace
{

    using tagl::PagedArray;

    constexpr std::size_t PageSize = 4;

    using IntArray     = PagedArray<int, PageSize>;
    using TrackedArray = PagedArray<Tracked, PageSize>;

    static_assert(std::is_default_constructible_v<IntArray>);
    static_assert(!std::is_copy_constructible_v<IntArray>);
    static_assert(!std::is_copy_assignable_v<IntArray>);
    static_assert(std::is_nothrow_move_constructible_v<IntArray>);
    static_assert(std::is_nothrow_move_assignable_v<IntArray>);

    static_assert(std::is_same_v<decltype(std::declval<IntArray&>().At(0)), int&>);
    static_assert(std::is_same_v<decltype(std::declval<const IntArray&>().At(0)), const int&>);
    static_assert(std::is_same_v<decltype(std::declval<IntArray&>().Emplace(0)), int&>);

    // Appends the values first, first + 1, ..., first + count - 1
    void Fill(auto& arr, const int count, const int first = 0)
    {
        for (int i = 0; i < count; ++i)
            arr.Emplace(first + i);
    }

} // namespace

TEST_CASE("PagedArray is empty by default", "[PagedArray]")
{
    IntArray arr;
    REQUIRE(arr.Size() == 0);

    // The exception type depends on whether the debug macros are enabled
    REQUIRE_THROWS_AS(arr.At(0), std::exception);

    SECTION("Clear, Recycle and Prune do nothing")
    {
        arr.Clear();
        REQUIRE(arr.Size() == 0);
        arr.Recycle();
        REQUIRE(arr.Size() == 0);
        arr.Prune();
        REQUIRE(arr.Size() == 0);

        arr.Emplace(1);
        REQUIRE(arr.Size() == 1);
        REQUIRE(arr.At(0) == 1);
    }
}

TEMPLATE_TEST_CASE_SIG("PagedArray stores items across pages", "[PagedArray]",
    ((std::size_t PageSz), PageSz), 1, 2, 8, 64)
{
    constexpr int itemCount = 3 * static_cast<int>(PageSz) + 1;

    PagedArray<int, PageSz> arr;
    for (int i = 0; i < itemCount; ++i)
    {
        REQUIRE(arr.Emplace(i * 10) == i * 10);
        REQUIRE(arr.Size() == static_cast<std::size_t>(i) + 1);
    }

    for (int i = 0; i < itemCount; ++i)
        REQUIRE(arr.At(i) == i * 10);

    REQUIRE_THROWS_AS(arr.At(itemCount), std::exception);
}

TEST_CASE("PagedArray::Emplace constructs items in place", "[PagedArray]")
{
    SECTION("Forwards any number of arguments")
    {
        PagedArray<std::string, PageSize> arr;
        REQUIRE(arr.Emplace() == "");
        REQUIRE(arr.Emplace("abc") == "abc");
        REQUIRE(arr.Emplace(3u, 'x') == "xxx");
        REQUIRE(arr.Size() == 3);
    }

    SECTION("Preserves value categories")
    {
        PagedArray<std::vector<int>, PageSize> arr;
        std::vector<int> source{1, 2, 3};

        arr.Emplace(source);
        REQUIRE(source == std::vector{1, 2, 3});

        const auto* const data = source.data();
        arr.Emplace(std::move(source));
        REQUIRE(arr.At(0) == std::vector{1, 2, 3});
        REQUIRE(arr.At(1).data() == data);
    }

    SECTION("Supports move-only items")
    {
        PagedArray<std::unique_ptr<int>, 1> arr;
        arr.Emplace(std::make_unique<int>(1));
        arr.Emplace(std::make_unique<int>(2));
        REQUIRE(*arr.At(0) == 1);
        REQUIRE(*arr.At(1) == 2);
    }

    SECTION("Returns a reference to the stored item")
    {
        IntArray arr;
        auto& item = arr.Emplace(1);
        REQUIRE(&item == &arr.At(0));
        item = 2;
        REQUIRE(arr.At(0) == 2);
    }

    SECTION("Accepts an item of the same array when a new page is needed")
    {
        PagedArray<std::string, 1> arr;
        const std::string text(100, 'x');
        arr.Emplace(text);
        arr.Emplace(arr.At(0));
        REQUIRE(arr.At(0) == text);
        REQUIRE(arr.At(1) == text);
    }
}

TEST_CASE("PagedArray::At provides access to items", "[PagedArray]")
{
    IntArray arr;
    Fill(arr, 6);

    SECTION("Items can be modified")
    {
        arr.At(5) = 50;
        REQUIRE(arr.At(5) == 50);
        REQUIRE(arr.At(4) == 4);
    }

    SECTION("Const access refers to the same items")
    {
        const auto& constArr = arr;
        for (int i = 0; i < 6; ++i)
            REQUIRE(&constArr.At(i) == &arr.At(i));
        REQUIRE_THROWS_AS(constArr.At(6), std::exception);
    }

    SECTION("Any integer type can be an index")
    {
        REQUIRE(arr.At(static_cast<unsigned char>(5)) == 5);
        REQUIRE(arr.At(5u) == 5);
        REQUIRE(arr.At(5ll) == 5);
        REQUIRE(arr.At(std::size_t{5}) == 5);
    }

    SECTION("Out-of-range indices are rejected")
    {
        REQUIRE_THROWS_AS(arr.At(6), std::exception);   // Unused slot of the last page
        REQUIRE_THROWS_AS(arr.At(8), std::exception);   // First slot of a missing page
        REQUIRE_THROWS_AS(arr.At(100), std::exception);
        REQUIRE_THROWS_AS(arr.At(-1), std::exception);
    }
}

TEST_CASE("PagedArray::PageItems provides access to pages", "[PagedArray]")
{
    IntArray arr;
    REQUIRE_THROWS(arr.PageItems(0));

    for (int i = 0; i < static_cast<int>(PageSize) + 1; ++i)
        arr.Emplace(i);

    REQUIRE(arr.PageItems(0).size() == PageSize);
    REQUIRE(arr.PageItems(1).size() == 1);
    REQUIRE(arr.PageItems(0).data() == &arr.At(0));
    REQUIRE(arr.PageItems(1).front() == static_cast<int>(PageSize));
    REQUIRE_THROWS(arr.PageItems(2));
}

TEST_CASE("PagedArray never relocates items when growing", "[PagedArray]")
{
    Tracked::ResetCounters();

    TrackedArray arr;
    std::vector<const Tracked*> addresses;
    for (int i = 0; i < 100; ++i)
        addresses.push_back(&arr.Emplace(i));

    REQUIRE(Tracked::relocations == 0);
    for (int i = 0; i < 100; ++i)
    {
        REQUIRE(&arr.At(i) == addresses[i]);
        REQUIRE(arr.At(i).value == i);
    }
}

TEST_CASE("PagedArray allocates pages on demand and releases everything on destruction", "[PagedArray]")
{
    Tracked::ResetCounters();
    {
        TrackedArray arr;
        REQUIRE(Tracked::livePages == 0);

        Fill(arr, 4);
        REQUIRE(Tracked::livePages == 1);

        Fill(arr, 1);
        REQUIRE(Tracked::livePages == 2);
        REQUIRE(Tracked::liveObjects == 5);
    }
    REQUIRE(Tracked::liveObjects == 0);
    REQUIRE(Tracked::livePages == 0);
}

TEST_CASE("PagedArray::Clear destroys items and releases pages", "[PagedArray]")
{
    Tracked::ResetCounters();

    TrackedArray arr;
    Fill(arr, 10);
    arr.Clear();

    REQUIRE(arr.Size() == 0);
    REQUIRE(Tracked::liveObjects == 0);
    REQUIRE(Tracked::livePages == 0);
    REQUIRE_THROWS_AS(arr.At(0), std::exception);

    Fill(arr, 6, 100);
    REQUIRE(arr.Size() == 6);
    REQUIRE(arr.At(0).value == 100);
    REQUIRE(arr.At(5).value == 105);
}

TEST_CASE("PagedArray::Recycle destroys items but keeps pages", "[PagedArray]")
{
    Tracked::ResetCounters();

    TrackedArray arr;
    Fill(arr, 10);
    const auto* const firstItem = &arr.At(0);
    const auto* const fifthItem = &arr.At(4);
    arr.Recycle();

    REQUIRE(arr.Size() == 0);
    REQUIRE(Tracked::liveObjects == 0);
    REQUIRE(Tracked::livePages == 3);
    REQUIRE_THROWS_AS(arr.At(0), std::exception);
    REQUIRE_THROWS_AS(arr.At(4), std::exception);

    SECTION("New items are placed into the recycled pages")
    {
        Fill(arr, 6, 100);
        REQUIRE(arr.Size() == 6);
        for (int i = 0; i < 6; ++i)
            REQUIRE(arr.At(i).value == 100 + i);

        REQUIRE(&arr.At(0) == firstItem);
        REQUIRE(&arr.At(4) == fifthItem);
        REQUIRE_THROWS_AS(arr.At(6), std::exception);
    }

    SECTION("The array can grow past the recycled pages")
    {
        Fill(arr, 20, 100);
        REQUIRE(arr.Size() == 20);
        for (int i = 0; i < 20; ++i)
            REQUIRE(arr.At(i).value == 100 + i);
    }
}

TEST_CASE("PagedArray does not allocate while recycled pages are available", "[PagedArray]")
{
    Tracked::ResetCounters();

    TrackedArray arr;
    Fill(arr, 12);
    REQUIRE(Tracked::livePages == 3);

    for (int cycle = 0; cycle < 5; ++cycle)
    {
        arr.Recycle();
        Fill(arr, 12);
    }
    CHECK(Tracked::livePages == 3);
}

TEST_CASE("PagedArray::Prune releases unused pages only", "[PagedArray]")
{
    Tracked::ResetCounters();

    TrackedArray arr;
    Fill(arr, 12);

    SECTION("Nothing is released when all pages are in use")
    {
        arr.Prune();
        REQUIRE(arr.Size() == 12);
        REQUIRE(Tracked::livePages == 3);
    }

    SECTION("All pages are released when there are no items")
    {
        arr.Recycle();
        arr.Prune();
        REQUIRE(arr.Size() == 0);
        REQUIRE(Tracked::livePages == 0);
    }

    SECTION("Pages after the last used one are released")
    {
        arr.Recycle();

        SECTION("One page in use")
        {
            Fill(arr, 1, 100);
            arr.Prune();
            REQUIRE(arr.Size() == 1);
            REQUIRE(Tracked::livePages == 1);
        }

        SECTION("Two pages in use")
        {
            Fill(arr, 5, 100);
            arr.Prune();
            REQUIRE(arr.Size() == 5);
            REQUIRE(Tracked::livePages == 2);
            REQUIRE(arr.At(4).value == 104);
        }
    }

    // The array stays usable in all cases
    const auto size = static_cast<int>(arr.Size());
    Fill(arr, 6, 200);
    REQUIRE(arr.Size() == static_cast<std::size_t>(size) + 6);
    for (int i = 0; i < 6; ++i)
        REQUIRE(arr.At(size + i).value == 200 + i);
}

TEST_CASE("PagedArray can be moved", "[PagedArray]")
{
    Tracked::ResetCounters();

    TrackedArray source;
    Fill(source, 6);
    const auto* const lastItem = &source.At(5);

    const auto checkTarget = [&](TrackedArray& target)
    {
        REQUIRE(target.Size() == 6);
        REQUIRE(&target.At(5) == lastItem);
        REQUIRE(Tracked::relocations == 0);
        REQUIRE(Tracked::liveObjects == 6);

        target.Emplace(6);
        REQUIRE(target.Size() == 7);
        REQUIRE(target.At(6).value == 6);
    };

    SECTION("Move construction")
    {
        TrackedArray target{std::move(source)};
        checkTarget(target);
    }

    SECTION("Move assignment replaces existing items")
    {
        TrackedArray target;
        Fill(target, 10, 100);
        target = std::move(source);
        checkTarget(target);
    }

    SECTION("A moved-from array can be reused after Clear")
    {
        const TrackedArray target{std::move(source)};
        source.Clear();
        REQUIRE(source.Size() == 0);

        Fill(source, 5, 100);
        REQUIRE(source.Size() == 5);
        REQUIRE(source.At(4).value == 104);
        REQUIRE(target.At(4).value == 4);
    }
}

TEST_CASE("PagedArray stays consistent when an item constructor throws", "[PagedArray]")
{
    struct ThrowsOnNegative
    {
        explicit ThrowsOnNegative(const int v) : value{v}
        {
            if (v < 0)
                throw std::invalid_argument{"negative value"};
        }
        int value;
    };

    PagedArray<ThrowsOnNegative, 2> arr;

    // Covers an empty array, a partially filled page, and a full page
    for (int i = 0; i < 5; ++i)
    {
        REQUIRE_THROWS_AS(arr.Emplace(-1), std::invalid_argument);
        REQUIRE(arr.Size() == static_cast<std::size_t>(i));

        arr.Emplace(i);
        REQUIRE(arr.Size() == static_cast<std::size_t>(i) + 1);
        REQUIRE(arr.At(i).value == i);
    }
}
