#pragma once

#include <brand.hpp>

namespace versions
{
    inline constexpr auto bootstrap_mutex_name = brand::bootstrap_mutex;
    inline constexpr auto launcher_mutex_name = brand::launcher_mutex;

    bool activate_running_window();
}
