#pragma once

#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include "Utils/NonCopyable.h"

namespace gamescope::pipewire_capture
{
// The worker owns one submitted buffer at a time. Reuse a single eventfd
// and register it once, even across unrelated stream and display nudges.
class CompletionEvent final : NonCopyable
{
public:
    ~CompletionEvent()
    {
        if (fd >= 0)
            close(fd);
    }

    int PollFd() const { return armed ? fd : -1; }
    int Timeout(bool pending) const { return pending && !armed ? 2 : -1; }

    template <typename Register>
    void Arm(Register registerEvent)
    {
        if (armed || disabled)
            return;

        if (fd < 0)
            fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);

        armed = fd >= 0 && registerEvent(fd);
        disabled = !armed;
    }

    // The signal only tells us when to check the Vulkan timeline again.
    bool ShouldCheck(short events)
    {
        if (!armed)
            return true;
        if (!events)
            return false;

        eventfd_t count;
        if (!(events & POLLIN) || eventfd_read(fd, &count) < 0)
            disabled = true;
        armed = false;
        return true;
    }

private:
    int fd = -1;
    bool armed = false;
    bool disabled = false;
};
}
