#include <catch2/catch_test_macros.hpp>
#include "pipewire_capture_event.hpp"

using gamescope::pipewire_capture::CompletionEvent;

TEST_CASE("A pending capture sleeps through unrelated nudges until its GPU event")
{
    CompletionEvent completion;
    CHECK(completion.Timeout(false) == -1);
    CHECK(completion.PollFd() == -1);
    CHECK(completion.ShouldCheck(0));

    int registrations = 0;
    auto registerEvent = [&](int) { ++registrations; return true; };
    completion.Arm(registerEvent);
    const int fd = completion.PollFd();
    REQUIRE(fd >= 0);
    CHECK(completion.Timeout(true) == -1);
    CHECK_FALSE(completion.ShouldCheck(0));
    completion.Arm(registerEvent);
    CHECK(registrations == 1);

    REQUIRE(eventfd_write(fd, 1) == 0);
    pollfd event{fd, POLLIN, 0};
    REQUIRE(poll(&event, 1, 0) == 1);
    CHECK(completion.ShouldCheck(event.revents));
    CHECK(completion.PollFd() == -1);
    CHECK(poll(&event, 1, 0) == 0);

    // The GPU may already have signalled when the event is registered.
    completion.Arm([&](int next) { return next == fd && eventfd_write(next, 1) == 0; });
    REQUIRE(poll(&event, 1, 0) == 1);
    CHECK(completion.ShouldCheck(event.revents));
}

TEST_CASE("Capture registration and poll failures keep the timed fallback alive")
{
    CompletionEvent completion;
    SECTION("unsupported event")
    {
        completion.Arm([](int) { return false; });
    }
    SECTION("unusable descriptor")
    {
        completion.Arm([](int) { return true; });
        CHECK(completion.ShouldCheck(POLLERR));
    }
    completion.Arm([](int) { FAIL("worker should stay in fallback"); return true; });
    CHECK(completion.PollFd() == -1);
    CHECK(completion.Timeout(true) == 2);
    CHECK(completion.ShouldCheck(0));
    CHECK(completion.Timeout(false) == -1);
}
