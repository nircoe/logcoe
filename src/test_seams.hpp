#pragma once

#include <ctime>
#include <optional>

namespace logcoe
{
    namespace internal
    {
        void force_terminal(bool is_forced);
        // std::nullopt goes back to the clock
        void force_time(std::optional<std::time_t> time);
    } // namespace internal
} // namespace logcoe
