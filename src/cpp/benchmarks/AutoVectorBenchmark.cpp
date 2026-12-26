// Compares auto_vector with std::vector and std::deque.
//
// Usage: benchmarks [int|struct64|string]...
//
// Prints the median time per item in nanoseconds. A '~' marks measurements that were not stable:
// their interquartile range is more than 10% of the median.

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <print>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#ifdef _WIN32
    #define WIN32_LEAN_AND_MEAN
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#endif

#include "AutoVector.hpp"

namespace
{

    using Clock = std::chrono::steady_clock;

    // Pins the process to a single core and requests the highest priority.
    // Returns false if the measurements would not be reliable.
    bool PrepareProcess()
    {
#ifdef _WIN32
        // Not core 0, because that one handles most interrupts.
        // Even logical processors belong to different physical cores if there is hyper-threading.
        constexpr DWORD_PTR preferred = DWORD_PTR{1} << 4;

        const auto process = GetCurrentProcess();
        DWORD_PTR allowed = 0, system = 0;
        if (!GetProcessAffinityMask(process, &allowed, &system))
            return false;
        const auto mask = (allowed & preferred) ? preferred : (allowed & (~allowed + 1));
        if (!SetProcessAffinityMask(process, mask))
            return false;

        // Without administrator rights, Windows silently grants HIGH instead of REALTIME
        SetPriorityClass(process, REALTIME_PRIORITY_CLASS);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

        DWORD_PTR actualMask = 0;
        GetProcessAffinityMask(process, &actualMask, &system);
        const auto priority = GetPriorityClass(process);
        const auto name     = priority == REALTIME_PRIORITY_CLASS ? "REALTIME"
                            : priority == HIGH_PRIORITY_CLASS     ? "HIGH"
                                                                  : "OTHER";
        std::println("Affinity mask: {:#x}, process priority: {}, thread priority: {}",
                     actualMask, name, GetThreadPriority(GetCurrentThread()));
        return actualMask == mask && (priority == REALTIME_PRIORITY_CLASS || priority == HIGH_PRIORITY_CLASS);
#else
        std::println("Warning: the process is neither pinned nor prioritized on this platform");
        return true;
#endif
    }

    void KeepAlive(const auto& value)
    {
        asm volatile("" : : "g"(&value) : "memory");
    }

// ----------------------------------------------------------------
// Items

    struct Struct64
    {
        std::uint64_t value;
        std::uint64_t rest[7];
    };

    template<class T>
    T MakeItem(const std::size_t i)
    {
        if constexpr (std::is_same_v<T, int>)
            return static_cast<int>(i);
        else if constexpr (std::is_same_v<T, Struct64>)
            return {i, {}};
        else
            return std::string(i % 16, 'x'); // Short enough to be stored inside the string object
    }

    std::uint64_t ValueOf(const int item)          { return static_cast<std::uint64_t>(item); }
    std::uint64_t ValueOf(const Struct64& item)    { return item.value; }
    std::uint64_t ValueOf(const std::string& item) { return item.size(); }

// ----------------------------------------------------------------
// Measurement

    struct Result
    {
        double median = 0;
        bool   stable = true;
    };

    // Measures all functions in turns, so that slow changes of the clock speed affect them equally
    template<std::size_t N>
    std::array<Result, N> Measure(const std::size_t itemCount, void (*const (&functions)[N])(std::size_t))
    {
        using namespace std::chrono_literals;

        const auto time = [&](const auto function, const std::size_t repeats)
        {
            const auto start = Clock::now();
            for (std::size_t i = 0; i < repeats; ++i)
                function(itemCount);
            return Clock::now() - start;
        };

        // A sample should take at least 1 ms
        std::array<std::size_t, N> repeats;
        for (std::size_t i = 0; i < N; ++i)
            for (repeats[i] = 1; functions[i] && time(functions[i], repeats[i]) < 1ms;)
                repeats[i] *= 2;

        const std::size_t sampleCount = itemCount >= 10'000'000 ? 7 : 31;
        std::array<std::vector<double>, N> samples;
        for (std::size_t s = 0; s < sampleCount; ++s)
            for (std::size_t i = 0; i < N; ++i)
                if (functions[i])
                {
                    const std::chrono::duration<double, std::nano> elapsed = time(functions[i], repeats[i]);
                    samples[i].push_back(elapsed.count() / static_cast<double>(repeats[i] * itemCount));
                }

        std::array<Result, N> results;
        for (std::size_t i = 0; i < N; ++i)
            if (functions[i])
            {
                std::ranges::sort(samples[i]);
                const auto iqr = samples[i][sampleCount * 3 / 4] - samples[i][sampleCount / 4];
                results[i]     = {samples[i][sampleCount / 2], iqr <= 0.1 * samples[i][sampleCount / 2]};
            }
        return results;
    }

// ----------------------------------------------------------------
// Operations

    template<class Cont>
    void Fill(Cont& cont, const std::size_t count)
    {
        for (std::size_t i = 0; i < count; ++i)
            cont.push_back(MakeItem<typename Cont::value_type>(i));
    }

    template<class Cont>
    [[gnu::noinline]] void FillByReference(Cont& cont, const std::size_t count)
    {
        Fill(cont, count);
    }

    // Includes the destruction of the container.
    // Where the loop is matters if the compiler uses SJLJ exceptions, like some MinGW builds: it keeps
    // variables in memory in functions that have local objects to destroy.
    template<class Cont, bool Reserve, bool ByReference = true>
    void PushBack(const std::size_t count)
    {
        Cont cont;
        if constexpr (Reserve)
            cont.reserve(count);
        if constexpr (ByReference)
            FillByReference(cont, count);
        else
            Fill(cont, count);
        KeepAlive(cont);
    }

    // The containers are filled only once, and shared by the measurements
    template<class Cont>
    Cont& Filled(const std::size_t count)
    {
        static Cont cont;
        if (cont.size() != count)
        {
            cont = Cont{};
            for (std::size_t i = 0; i < count; ++i)
                cont.push_back(MakeItem<typename Cont::value_type>(i));
        }
        return cont;
    }

    template<class Cont>
    [[gnu::noinline]] void Iterate(const std::size_t count)
    {
        std::uint64_t sum = 0;
        for (const auto& item : Filled<Cont>(count))
            sum += ValueOf(item);
        KeepAlive(sum);
    }

    template<class Cont>
    [[gnu::noinline]] void IterateSegments(const std::size_t count)
    {
        std::uint64_t sum = 0;
        for (const auto segment : Filled<Cont>(count).segments())
            for (const auto& item : segment)
                sum += ValueOf(item);
        KeepAlive(sum);
    }

    template<class Cont>
    [[gnu::noinline]] void RandomAccess(const std::size_t count)
    {
        const auto&   cont  = Filled<Cont>(count);
        std::uint64_t sum   = 0;
        std::uint64_t state = 1;
        for (std::size_t i = 0; i < count; ++i)
        {
            state = state * 6364136223846793005u + 1442695040888963407u;
            // Maps the upper 32 bits to [0, count) without a division
            sum += ValueOf(cont[((state >> 32) * count) >> 32]);
        }
        KeepAlive(sum);
    }

// ----------------------------------------------------------------
// Report

    using Function = void (*)(std::size_t);

    void PrintRow(const std::string_view operation, const std::size_t count, const Function (&functions)[4])
    {
        std::print("{:<22}{:>10}", operation, count);
        for (std::size_t i = 0; const auto& [median, stable] : Measure(count, functions))
        {
            if (functions[i++])
                std::print("{:>13.3f}{}", median, stable ? ' ' : '~');
            else
                std::print("{:>13} ", "-");
        }
        std::println("");
        std::fflush(stdout);
    }

    template<class T>
    void Run(const std::string_view name)
    {
        using Vector     = std::vector<T>;
        using Deque      = std::deque<T>;
        using Relocating = tagl::auto_vector<T>;
        using Stable     = tagl::stable_auto_vector<T>;

        std::println("\n{} ({} bytes), ns per item\n{:<22}{:>10}{:>13} {:>13} {:>13} {:>13}", name, sizeof(T),
                     "operation", "items", "std::vector", "std::deque", "relocating", "stable");

        constexpr std::size_t counts[] = {16, 1'000, 100'000, 10'000'000};
        for (const auto count : counts)
            PrintRow("push_back", count,
                {PushBack<Vector, false>, PushBack<Deque, false>, PushBack<Relocating, false>, PushBack<Stable, false>});
        for (const auto count : counts)
            PrintRow("push_back, local", count,
                {PushBack<Vector, false, false>, PushBack<Deque, false, false>,
                 PushBack<Relocating, false, false>, PushBack<Stable, false, false>});
        for (const auto count : counts)
            PrintRow("reserve + push_back", count,
                {PushBack<Vector, true>, nullptr, PushBack<Relocating, true>, PushBack<Stable, true>});
        for (const auto count : counts)
        {
            PrintRow("iterate", count, {Iterate<Vector>, Iterate<Deque>, Iterate<Relocating>, Iterate<Stable>});
            PrintRow("iterate segments()", count, {nullptr, nullptr, IterateSegments<Relocating>, IterateSegments<Stable>});
            PrintRow("random access", count,
                {RandomAccess<Vector>, RandomAccess<Deque>, RandomAccess<Relocating>, nullptr});
        }

        // Free the memory before the next item type
        Filled<Vector>(0);
        Filled<Deque>(0);
        Filled<Relocating>(0);
        Filled<Stable>(0);
    }

} // namespace

int main(const int argc, const char* const* const argv)
{
#ifdef ENABLE_DEBUG_MACROS
    std::println("Warning: debug checks are enabled, use a Release build");
#endif

    if (!PrepareProcess())
    {
        std::println(stderr, "Cannot pin the process to a core or raise its priority");
        return 1;
    }

    const auto selected = [&](const std::string_view name)
    {
        return argc < 2 || std::ranges::contains(argv + 1, argv + argc, name);
    };
    if (selected("int"))
        Run<int>("int");
    if (selected("struct64"))
        Run<Struct64>("struct64");
    if (selected("string"))
        Run<std::string>("string");
}
