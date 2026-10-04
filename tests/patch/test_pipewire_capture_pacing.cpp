#include <catch2/catch_test_macros.hpp>
#include "pipewire_capture_pacing.hpp"

#include <random>
#include <vector>

using gamescope::pipewire_capture::Pacer;
using gamescope::pipewire_capture::Interval;

namespace
{
constexpr uint64_t RefreshPeriod(uint64_t hz)
{
    return 1'000'000'000 / hz;
}

constexpr uint64_t TickTime(uint64_t tick, uint64_t hz)
{
    return tick * 1'000'000'000 / hz;
}

bool SubmitFrame()
{
    return true;
}

std::vector<uint64_t> CapturedTicks(uint64_t hz, uint64_t interval, uint64_t ticks, int64_t jitter, uint64_t refreshPeriod)
{
    std::mt19937_64 rng(hz * 7919 + ticks);
    std::uniform_int_distribution<int64_t> offset(-jitter, jitter);
    Pacer pacer;
    std::vector<uint64_t> captured;
    for (uint64_t tick = 0; tick < ticks; ++tick)
    {
        const uint64_t now = 1'000'000'000 + tick * 1'000'000'000 / hz + offset(rng);
        if (pacer.CaptureIfDue(now, interval, refreshPeriod, SubmitFrame))
            captured.push_back(tick);
    }
    return captured;
}

template <typename SubmitsAt>
std::vector<uint64_t> SubmittedTicks(uint64_t hz, uint64_t interval, uint64_t ticks, SubmitsAt submitsAt)
{
    Pacer pacer;
    std::vector<uint64_t> submitted;
    for (uint64_t tick = 0; tick < ticks; ++tick)
    {
        if (pacer.CaptureIfDue(TickTime(tick, hz), interval, RefreshPeriod(hz), [&] { return submitsAt(tick); }))
            submitted.push_back(tick);
    }
    return submitted;
}

void RequireUniformGaps(const std::vector<uint64_t> &captured, uint64_t gap)
{
    REQUIRE(captured.size() > 1);
    REQUIRE(captured.front() == 0);
    for (size_t i = 1; i < captured.size(); ++i)
        REQUIRE(captured[i] - captured[i - 1] == gap);
}
}

TEST_CASE("Capture honors a 60 FPS consumer on a 240 Hz output", "[pipewire_capture]")
{
    Pacer pacer;
    unsigned captures = 0;
    for (uint64_t tick = 0; tick < 240; ++tick)
        captures += pacer.CaptureIfDue(tick * 1'000'000'000 / 240, Interval(60, 1), RefreshPeriod(240), SubmitFrame);
    REQUIRE(captures == 60);
}

TEST_CASE("Divisor rates capture every Nth vblank despite timestamp jitter", "[pipewire_capture]")
{
    for (int64_t jitter : { 0, 50'000 })
    {
        RequireUniformGaps(CapturedTicks(240, Interval(60, 1), 240 * 10, jitter, RefreshPeriod(240)), 4);
        RequireUniformGaps(CapturedTicks(240, Interval(240, 1), 240 * 10, jitter, RefreshPeriod(240)), 1);
        RequireUniformGaps(CapturedTicks(240, Interval(240, 1), 240 * 10, jitter, 0), 1);
        RequireUniformGaps(CapturedTicks(144, Interval(72, 1), 144 * 10, jitter, RefreshPeriod(144)), 2);
    }
}

TEST_CASE("Non-divisor rates keep the negotiated long-run rate", "[pipewire_capture]")
{
    for (int64_t jitter : { 0, 50'000 })
    {
        const auto captured = CapturedTicks(144, Interval(50, 1), 144 * 10, jitter, RefreshPeriod(144));
        REQUIRE(captured.size() >= 499);
        REQUIRE(captured.size() <= 501);
        for (size_t i = 1; i < captured.size(); ++i)
        {
            REQUIRE(captured[i] - captured[i - 1] >= 2);
            REQUIRE(captured[i] - captured[i - 1] <= 3);
        }
        const auto unknownRefresh = CapturedTicks(240, Interval(60, 1), 240 * 10, jitter, 0);
        REQUIRE(unknownRefresh.size() >= 599);
        REQUIRE(unknownRefresh.size() <= 601);
    }
}

TEST_CASE("Capture handles fractional rates and lower output refresh", "[pipewire_capture]")
{
    Pacer fractional;
    unsigned captures = 0;
    for (uint64_t tick = 0; tick < 240 * 10; ++tick)
        captures += fractional.CaptureIfDue(tick * 1'000'000'000 / 240, Interval(60'000, 1001), RefreshPeriod(240), SubmitFrame);
    REQUIRE(captures == 600);
    Pacer slow;
    for (uint64_t tick = 0; tick < 30; ++tick)
        REQUIRE(slow.CaptureIfDue(tick * 1'000'000'000 / 30, Interval(60, 1), RefreshPeriod(30), SubmitFrame));
}

TEST_CASE("Stalls do not cause catch-up capture bursts", "[pipewire_capture]")
{
    Pacer pacer;
    const auto interval = Interval(60, 1);
    const auto refresh = RefreshPeriod(240);
    REQUIRE(pacer.CaptureIfDue(0, interval, refresh, SubmitFrame));
    REQUIRE(pacer.CaptureIfDue(10'000'000'000, interval, refresh, SubmitFrame));
    REQUIRE_FALSE(pacer.CaptureIfDue(10'001'000'000, interval, refresh, SubmitFrame));
    REQUIRE_FALSE(pacer.CaptureIfDue(10'004'166'666, interval, refresh, SubmitFrame));
    REQUIRE_FALSE(pacer.CaptureIfDue(10'012'500'000, interval, refresh, SubmitFrame));
    REQUIRE(pacer.CaptureIfDue(10'016'666'666, interval, refresh, SubmitFrame));
}

TEST_CASE("Negotiation changes reset pacing; absent rates stay unrestricted", "[pipewire_capture]")
{
    Pacer pacer;
    REQUIRE(pacer.CaptureIfDue(0, Interval(30, 1), 0, SubmitFrame));
    REQUIRE_FALSE(pacer.CaptureIfDue(1, Interval(30, 1), 0, SubmitFrame));
    REQUIRE(pacer.CaptureIfDue(2, Interval(60, 1), 0, SubmitFrame));
    REQUIRE(pacer.CaptureIfDue(3, 0, 0, SubmitFrame));
    REQUIRE(pacer.CaptureIfDue(4, 0, 0, SubmitFrame));
    REQUIRE(Interval(0, 1) == 0);
    REQUIRE(Interval(60, 0) == 0);
}

TEST_CASE("A due capture that submits no frame is attempted again at the next vblank", "[pipewire_capture]")
{
    const auto submitted = SubmittedTicks(240, Interval(60, 1), 24, [](uint64_t tick) { return tick != 4 && tick != 5; });
    REQUIRE(submitted == std::vector<uint64_t>{ 0, 6, 10, 14, 18, 22 });
}

TEST_CASE("A change after an unchanged scene is captured at the next vblank", "[pipewire_capture]")
{
    const auto submitted = SubmittedTicks(240, Interval(60, 1), 24, [](uint64_t tick) { return tick == 0 || tick >= 13; });
    REQUIRE(submitted == std::vector<uint64_t>{ 0, 13, 17, 21 });
}

TEST_CASE("Retried captures keep frames an interval apart, less one refresh period", "[pipewire_capture]")
{
    for (uint64_t hz : { 60, 144, 240 })
    {
        for (uint32_t fps : { 30, 50, 60, 72, 120 })
        {
            std::mt19937_64 rng(hz * 31 + fps);
            std::bernoulli_distribution submits(0.3);
            const uint64_t interval = Interval(fps, 1);
            const auto submitted = SubmittedTicks(hz, interval, hz * 10, [&](uint64_t) { return submits(rng); });
            REQUIRE(submitted.size() > 1);
            REQUIRE(submitted.size() <= 10 * fps + 1);
            for (size_t i = 1; i < submitted.size(); ++i)
                REQUIRE(TickTime(submitted[i], hz) - TickTime(submitted[i - 1], hz) + RefreshPeriod(hz) >= interval);
        }
    }
}

TEST_CASE("VRR wakes share the display rate limit even without a consumer limit", "[pipewire_capture]")
{
    constexpr uint64_t ms = 1'000'000;
    for (uint64_t limit : { uint64_t{0}, Interval(120, 1) })
    {
        Pacer pacer;
        const auto due = [&](uint64_t time, bool timer) {
            return pacer.CaptureIfDue(time * ms, limit, RefreshPeriod(60), SubmitFrame, timer);
        };
        REQUIRE(due(17, true));
        REQUIRE_FALSE(due(22, false));
        REQUIRE_FALSE(due(27, false));
        REQUIRE_FALSE(due(32, false));
        REQUIRE(due(34, false));
        REQUIRE_FALSE(due(35, true));
        REQUIRE(due(50, true));
    }
}
