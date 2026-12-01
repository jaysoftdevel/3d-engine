#pragma once
namespace rf::gfx::lighting {
// Identifiers for the visibility buffer: batch, instance within the batch and the triangle within the drawn mesh.
inline const char *visibilityFragment = R"GLSL(#version 330 core
flat in int instanceIndex;
uniform int batchId;
layout(location=0)out uvec4 ids;
void main(){ids=uvec4(uint(batchId),uint(instanceIndex),uint(gl_PrimitiveID),1u);}
)GLSL";
}
