#pragma once

#include "jsd/project.hpp"
#include <iosfwd>

namespace jsd::project {
inline constexpr uint32_t nurbsMagic = 0x4e44534a; // JSDN
std::shared_ptr<Mesh> readNurbsSurface(std::istream &input);
}
