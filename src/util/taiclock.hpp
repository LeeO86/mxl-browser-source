// SPDX-License-Identifier: MIT
// The host clock's TAI offset: every grain and sample index comes from CLOCK_TAI (SPEC §2.2), which
// is only right when the kernel knows TAI − UTC. Hosts without a time service often have 0.
#pragma once

#include <cmath>
#include <ctime>

namespace mbs::util
{
    constexpr int kTaiMinusUtc = 37; // since 2017-01-01; a new leap second changes it

    inline int hostTaiOffset()
    {
        timespec tai{};
        timespec utc{};
        ::clock_gettime(CLOCK_TAI, &tai);
        ::clock_gettime(CLOCK_REALTIME, &utc);
        return static_cast<int>(std::lround(static_cast<double>(tai.tv_sec - utc.tv_sec) + static_cast<double>(tai.tv_nsec - utc.tv_nsec) / 1e9));
    }

    inline bool timingTrusted()
    {
        return hostTaiOffset() == kTaiMinusUtc;
    }
}
