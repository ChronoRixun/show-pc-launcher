#include "test.hpp"

#include <brand.hpp>

TEST(community_action_targets_the_project_invite)
{
    CHECK(std::wstring_view(brand::community_url) == L"https://discord.gg/uJ729Q9TYJ");
}
