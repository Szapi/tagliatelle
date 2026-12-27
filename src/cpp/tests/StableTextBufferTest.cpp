#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "Reflection.hpp"
#include "StableTextBuffer.hpp"

using namespace std::string_view_literals;

namespace
{

    using tagl::StableTextBuffer;

    constexpr std::size_t PageSize = 8;

    using Buffer = StableTextBuffer<PageSize>;

    static_assert(std::is_default_constructible_v<Buffer>);
    static_assert(!std::is_copy_constructible_v<Buffer>);
    static_assert(!std::is_copy_assignable_v<Buffer>);
    static_assert(std::is_nothrow_move_constructible_v<Buffer>);
    static_assert(std::is_nothrow_move_assignable_v<Buffer>);

    // Number of allocated pages. The public interface does not expose it,
    // but it is the only difference between Clear, Recycle and Prune in some cases.
    template<std::size_t PageSz>
    std::ptrdiff_t PageCount(const StableTextBuffer<PageSz>& buf)
    {
        return std::ranges::distance(buf.[:tagl::MemberByName(^^StableTextBuffer<PageSz>, "pages"):]);
    }

    // Stores one page-sized string per letter, returns the views in the same order
    std::vector<std::string_view> FillPages(Buffer& buf, const std::string_view letters)
    {
        std::vector<std::string_view> views;
        for (const char letter : letters)
            views.push_back(buf.Store(std::string(PageSize, letter)));
        return views;
    }

} // namespace

TEST_CASE("StableTextBuffer is empty by default", "[StableTextBuffer]")
{
    Buffer buf;
    REQUIRE(PageCount(buf) == 0);

    SECTION("Clear, Recycle and Prune do nothing")
    {
        buf.Clear();
        REQUIRE(PageCount(buf) == 0);
        buf.Recycle();
        REQUIRE(PageCount(buf) == 0);
        buf.Prune();
        REQUIRE(PageCount(buf) == 0);

        REQUIRE(buf.Store("abc") == "abc");
        REQUIRE(PageCount(buf) == 1);
    }
}

TEST_CASE("StableTextBuffer::Store copies the string", "[StableTextBuffer]")
{
    Buffer buf;

    SECTION("The view is independent of the source")
    {
        std::string source = "abc";
        const auto view = buf.Store(source);
        REQUIRE(view.data() != source.data());

        source = "xyz";
        REQUIRE(view == "abc");
    }

    SECTION("Null characters are preserved")
    {
        REQUIRE(buf.Store("a\0b\0"sv) == "a\0b\0"sv);
    }

    SECTION("Equal strings are stored separately")
    {
        const auto first  = buf.Store("abc");
        const auto second = buf.Store("abc");
        REQUIRE(first == second);
        REQUIRE(first.data() != second.data());
    }

    SECTION("Views of the same buffer can be stored")
    {
        const auto original = buf.Store("abcdef");
        const auto copy     = buf.Store(original.substr(1, 4)); // Needs a new page
        const auto copy2    = buf.Store(copy.substr(1, 2));     // Fits into the same page
        REQUIRE(PageCount(buf) == 2);
        REQUIRE(original == "abcdef");
        REQUIRE(copy == "bcde");
        REQUIRE(copy2 == "cd");
    }
}

TEMPLATE_TEST_CASE_SIG("StableTextBuffer never invalidates views when growing", "[StableTextBuffer]",
    ((std::size_t PageSz), PageSz), 1, 2, 8, 64)
{
    StableTextBuffer<PageSz> buf;

    std::vector<std::string>      expected;
    std::vector<std::string_view> views;
    std::vector<const char*>      addresses;

    // Cycles through every possible length, starting over with different letters
    const auto storeMany = [&]
    {
        for (std::size_t i = 0; i < 200; ++i)
        {
            const auto letter = static_cast<char>('a' + i % 26);
            expected.emplace_back(i % PageSz + 1, letter);
            views.push_back(buf.Store(expected.back()));
            addresses.push_back(views.back().data());
        }
    };

    const auto checkAll = [&]
    {
        for (std::size_t i = 0; i < views.size(); ++i)
        {
            REQUIRE(views[i] == expected[i]);
            REQUIRE(views[i].data() == addresses[i]);
        }
    };

    storeMany();
    REQUIRE(PageCount(buf) > 1);
    checkAll();

    SECTION("Recycled pages are filled without overlaps")
    {
        buf.Recycle();
        expected.clear();
        views.clear();
        addresses.clear();

        // The second round needs more pages than the recycled ones
        storeMany();
        storeMany();
        checkAll();
    }
}

TEST_CASE("StableTextBuffer allocates pages on demand", "[StableTextBuffer]")
{
    Buffer buf;

    SECTION("Strings share a page until it is full")
    {
        const auto first  = buf.Store("abc");
        const auto second = buf.Store("defgh");
        REQUIRE(PageCount(buf) == 1);
        REQUIRE(second.data() == first.data() + first.size());

        REQUIRE(buf.Store("i") == "i");
        REQUIRE(PageCount(buf) == 2);
    }

    SECTION("A string can fill a whole page")
    {
        const auto views = FillPages(buf, "ab");
        REQUIRE(views[0] == "aaaaaaaa");
        REQUIRE(views[1] == "bbbbbbbb");
        REQUIRE(PageCount(buf) == 2);
    }

    SECTION("A string that does not fit into the remaining space gets a new page")
    {
        const auto first  = buf.Store("abcdef");
        const auto second = buf.Store("ghi");
        REQUIRE(PageCount(buf) == 2);
        REQUIRE(first == "abcdef");
        REQUIRE(second == "ghi");
    }
}

TEST_CASE("StableTextBuffer does not use any space for empty strings", "[StableTextBuffer]")
{
    Buffer buf;

    REQUIRE(buf.Store("").empty());
    REQUIRE(buf.Store(std::string_view{}).empty());
    REQUIRE(buf.Store("").data() == nullptr); // Does not refer to the given string
    REQUIRE(PageCount(buf) == 0);

    const auto first = buf.Store("abc");
    REQUIRE(buf.Store("").empty());
    const auto second = buf.Store("defgh");
    REQUIRE(second.data() == first.data() + first.size());

    // The page is full
    REQUIRE(buf.Store("").empty());
    REQUIRE(PageCount(buf) == 1);
}

TEST_CASE("StableTextBuffer has pages of the same size for wider characters", "[StableTextBuffer]")
{
    StableTextBuffer<PageSize, char16_t> buf; // 4 characters in each page

    const auto first  = buf.Store(u"ab");
    const auto second = buf.Store(u"cd");
    REQUIRE(second.data() == first.data() + 2);

    const auto third = buf.Store(u"efgh");
    REQUIRE(third.data() != second.data() + 2);
    REQUIRE(first == u"ab");
    REQUIRE(second == u"cd");
    REQUIRE(third == u"efgh");
}

#ifdef ENABLE_DEBUG_MACROS

// The length is not checked without the debug macros
TEST_CASE("StableTextBuffer rejects strings longer than a page", "[StableTextBuffer]")
{
    const std::string tooLong(PageSize + 1, 'x');

    Buffer buf;
    REQUIRE_THROWS_AS(buf.Store(tooLong), std::runtime_error);
    REQUIRE(PageCount(buf) == 0);

    const auto first = buf.Store("abc");
    REQUIRE_THROWS_AS(buf.Store(tooLong), std::runtime_error);
    const auto second = buf.Store("defgh");

    REQUIRE(PageCount(buf) == 1);
    REQUIRE(first == "abc");
    REQUIRE(second == "defgh");
}

#endif

TEST_CASE("StableTextBuffer::Clear releases all pages", "[StableTextBuffer]")
{
    Buffer buf;
    FillPages(buf, "abc");

    SECTION("Pages in use")
    {
        buf.Clear();
    }

    SECTION("Recycled pages")
    {
        buf.Recycle();
        buf.Clear();
    }

    REQUIRE(PageCount(buf) == 0);

    const auto views = FillPages(buf, "xy");
    REQUIRE(views[0] == "xxxxxxxx");
    REQUIRE(views[1] == "yyyyyyyy");
    REQUIRE(PageCount(buf) == 2);
}

TEST_CASE("StableTextBuffer::Recycle keeps pages for reuse", "[StableTextBuffer]")
{
    Buffer buf;
    const auto oldViews = FillPages(buf, "abc");
    buf.Recycle();
    REQUIRE(PageCount(buf) == 3);

    SECTION("Pages are reused in the order of allocation")
    {
        const auto newViews = FillPages(buf, "xyz");
        REQUIRE(PageCount(buf) == 3);
        for (std::size_t i = 0; i < 3; ++i)
            REQUIRE(newViews[i].data() == oldViews[i].data());

        REQUIRE(newViews[0] == "xxxxxxxx");
        REQUIRE(newViews[1] == "yyyyyyyy");
        REQUIRE(newViews[2] == "zzzzzzzz");
    }

    SECTION("Strings share a recycled page until it is full")
    {
        const auto first  = buf.Store("abc");
        const auto second = buf.Store("defgh");
        const auto third  = buf.Store("i");
        REQUIRE(first.data() == oldViews[0].data());
        REQUIRE(second.data() == oldViews[0].data() + first.size());
        REQUIRE(third.data() == oldViews[1].data());
    }

    SECTION("The buffer can grow past the recycled pages")
    {
        const auto newViews = FillPages(buf, "vwxyz");
        REQUIRE(PageCount(buf) == 5);
        for (std::size_t i = 0; i < 5; ++i)
            REQUIRE(newViews[i] == std::string(PageSize, "vwxyz"[i]));
    }

    SECTION("Recycling again before any reuse changes nothing")
    {
        buf.Recycle();
        REQUIRE(PageCount(buf) == 3);

        // The last string would fit into the first page, but the order of allocation is kept
        const auto first  = buf.Store("abcdef");
        const auto second = buf.Store("xxxxxxxx");
        const auto third  = buf.Store("gh");
        REQUIRE(first.data() == oldViews[0].data());
        REQUIRE(second.data() == oldViews[1].data());
        REQUIRE(third.data() == oldViews[2].data());
    }

    SECTION("Partially reused pages can be recycled again")
    {
        FillPages(buf, "x");
        REQUIRE(buf.Store("y") == "y");
        buf.Recycle();

        const auto newViews = FillPages(buf, "xyz");
        REQUIRE(PageCount(buf) == 3);
        for (std::size_t i = 0; i < 3; ++i)
            REQUIRE(newViews[i].data() == oldViews[i].data());
    }
}

TEST_CASE("StableTextBuffer::Prune releases unused pages only", "[StableTextBuffer]")
{
    Buffer buf;
    const auto oldViews = FillPages(buf, "abc");

    SECTION("Nothing is released when all pages are in use")
    {
        buf.Prune();
        REQUIRE(PageCount(buf) == 3);
        REQUIRE(oldViews[0] == "aaaaaaaa");
        REQUIRE(oldViews[1] == "bbbbbbbb");
        REQUIRE(oldViews[2] == "cccccccc");
    }

    SECTION("All pages are released when there are no strings")
    {
        buf.Recycle();
        buf.Prune();
        REQUIRE(PageCount(buf) == 0);
    }

    SECTION("Recycled pages that were not reused are released")
    {
        buf.Recycle();

        SECTION("One page in use")
        {
            const auto first = buf.Store("abc");
            buf.Prune();
            REQUIRE(PageCount(buf) == 1);
            REQUIRE(first == "abc");

            // The remaining space of the page is still available
            const auto second = buf.Store("defgh");
            REQUIRE(PageCount(buf) == 1);
            REQUIRE(second.data() == first.data() + first.size());
        }

        SECTION("Two pages in use")
        {
            const auto newViews = FillPages(buf, "xy");
            buf.Prune();
            REQUIRE(PageCount(buf) == 2);
            REQUIRE(newViews[0] == "xxxxxxxx");
            REQUIRE(newViews[1] == "yyyyyyyy");
        }
    }

    // The buffer stays usable in all cases
    const auto pageCount = PageCount(buf);
    const auto newViews  = FillPages(buf, "vw");
    REQUIRE(PageCount(buf) == pageCount + 2);
    REQUIRE(newViews[0] == "vvvvvvvv");
    REQUIRE(newViews[1] == "wwwwwwww");
}

TEST_CASE("StableTextBuffer can be moved", "[StableTextBuffer]")
{
    Buffer source;

    SECTION("Views remain valid")
    {
        const auto first = source.Store("abc");

        const auto checkTarget = [&](Buffer& target)
        {
            REQUIRE(PageCount(target) == 1);
            REQUIRE(first == "abc");

            // Storing continues on the same page
            const auto second = target.Store("defgh");
            REQUIRE(PageCount(target) == 1);
            REQUIRE(second.data() == first.data() + first.size());
        };

        SECTION("Move construction")
        {
            Buffer target{std::move(source)};
            checkTarget(target);
        }

        SECTION("Move assignment replaces existing pages")
        {
            Buffer target;
            FillPages(target, "xyz");
            target.Recycle();
            target = std::move(source);
            checkTarget(target);
        }
    }

    SECTION("Recycled pages are moved too")
    {
        const auto oldViews = FillPages(source, "abc");
        source.Recycle();

        Buffer target{std::move(source)};
        const auto newViews = FillPages(target, "xyz");
        REQUIRE(PageCount(target) == 3);
        for (std::size_t i = 0; i < 3; ++i)
            REQUIRE(newViews[i].data() == oldViews[i].data());
    }

    SECTION("A moved-from buffer can be reused after Clear")
    {
        const auto oldViews = FillPages(source, "ab");
        const Buffer target{std::move(source)};
        source.Clear();
        REQUIRE(PageCount(source) == 0);

        const auto newViews = FillPages(source, "xy");
        REQUIRE(newViews[0] == "xxxxxxxx");
        REQUIRE(newViews[1] == "yyyyyyyy");
        REQUIRE(oldViews[0] == "aaaaaaaa");
        REQUIRE(oldViews[1] == "bbbbbbbb");
    }
}

TEST_CASE("StableTextBuffer::StorageInterface stores into the buffer", "[StableTextBuffer]")
{
    Buffer buf;
    auto storage = buf.GetInterface();
    auto copy    = storage;
    REQUIRE(PageCount(buf) == 0);

    // The buffer and all of its interfaces share the same page
    const auto first  = buf.Store("ab");
    const auto second = storage.Store("cd");
    const auto third  = copy.Store("ef");
    REQUIRE(PageCount(buf) == 1);
    REQUIRE(second.data() == first.data() + 2);
    REQUIRE(third.data() == first.data() + 4);

    REQUIRE(first == "ab");
    REQUIRE(second == "cd");
    REQUIRE(third == "ef");
}
