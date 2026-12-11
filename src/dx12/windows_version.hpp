#pragma once

#include <optional>

namespace rf::gfx::dx12 {
struct WindowsVersion {
    unsigned major{}, build{};
    std::optional<unsigned> revision;
};

// These are the Windows servicing builds that introduced the Agility loader.
constexpr bool supportsWindowsD3D12(WindowsVersion version) noexcept {
    if (version.major<10u || version.build<18363u) return false;
    if (version.build==18363u) return version.revision.value_or(0u)>=1350u;
    if (version.build==19041u || version.build==19042u)
        return version.revision.value_or(0u)>=789u;
    return true;
}

WindowsVersion windowsVersion() noexcept;
}
