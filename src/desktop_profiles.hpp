// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "save_format.hpp"
#include <array>
#include <optional>

namespace bettermule::desktop {

struct ProfileChoice {
    const wchar_t* label;
    std::optional<CharacterProfile> profile;

    constexpr bool includes(CharacterProfile item) const
    {
        return !profile || (item.era == profile->era && item.hardcore == profile->hardcore);
    }
};

inline constexpr std::array profileChoices{
    ProfileChoice{L"All profiles", std::nullopt},
    ProfileChoice{L"Warlock · Softcore", CharacterProfile{3, false}},
    ProfileChoice{L"Warlock · Hardcore", CharacterProfile{3, true}},
    ProfileChoice{L"Expansion · Softcore", CharacterProfile{2, false}},
    ProfileChoice{L"Expansion · Hardcore", CharacterProfile{2, true}},
};

inline const wchar_t* profileName(CharacterProfile profile)
{
    for (std::size_t i = 1; i < profileChoices.size(); ++i) {
        if (profileChoices[i].includes(profile)) return profileChoices[i].label;
    }
    return L"Unknown profile";
}

} // namespace bettermule::desktop
