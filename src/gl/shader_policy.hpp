#pragma once
#include <cstdint>
#include <string_view>

namespace rf::gfx::detail {
// Mesa 25.0 can dereference absent debug names in glGetProgramBinary
// for a specialized SPIR-V program. Use its GLSL driver cache instead.
// Direct specialization is still safe without program serialization.
constexpr bool maySpecialize(std::string_view version, bool persistBinary) {
    return !persistBinary || version.find("Mesa")==std::string_view::npos;
}

constexpr std::uint64_t sourceKey(std::string_view vertex,std::string_view fragment,
                               std::string_view control,std::string_view evaluation) {
    std::uint64_t value=14695981039346656037ull;
    const auto append=[&](unsigned char c){ value=(value^c)*1099511628211ull; };
    for (unsigned char c:vertex) append(c);
    append(0);
    for (unsigned char c:fragment) append(c);
    append(0);
    for (unsigned char c:control) append(c);
    append(0);
    for (unsigned char c:evaluation) append(c);
    return value;
}
} // namespace rf::gfx::detail
