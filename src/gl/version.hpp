#pragma once

#include "frontier/platform.hpp"
#include <array>
#include <string>
#include <string_view>

namespace rf::gl_version {
// desktopOpenGLMinor stays at 6 for the public 4.6 capability query.
inline constexpr int minimumMinor=5;
inline constexpr std::array minorVersions{desktopOpenGLMinor,minimumMinor};

inline constexpr bool supports(int major,int minor,int requiredMinor) noexcept {
    return major>desktopOpenGLMajor || (major==desktopOpenGLMajor && minor>=requiredMinor);
}

// Keep source line numbers and specializations intact. Only change the
// engine's version directive, never the contents of comments or macros.
inline void use450(std::string& source) {
    constexpr std::string_view directive="#version 460 core";
    const auto start=source.find_first_not_of(" \t\r\n");
    if (start!=std::string::npos && source.compare(start,directive.size(),directive)==0)
        source.replace(start,directive.size(),"#version 450 core");
}
} // namespace rf::gl_version
