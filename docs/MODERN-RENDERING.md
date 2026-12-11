# Modern rendering extensions

These features sit on top of the OpenGL pipeline described in [FEATURES.md](FEATURES.md) and [MODERN-LIGHTING.md](MODERN-LIGHTING.md). Every one is opt-in, off in the legacy preset, and capability-gated. `resolveSettings` clears an unsupported request and records the reason in `SettingsReport::adjustments`; the requested value is kept. A `Capabilities` flag is set only when the entry points resolved and the path works. The offscreen test context requests GL 4.6, then 4.3, 4.2 and 3.3.

## Frame order

Shadow maps and reflection captures precede the camera's opaque geometry pass. Opaque depth and material data drive ambient occlusion, direct-light filtering, indirect lighting and reflections. The engine composes atmospheric scattering over that HDR image. Glass, glow and particles then compose in depth order. Transparent surfaces evaluate haze at their own positions, and soft particles sample the finished opaque depth.

Temporal reconstruction runs on the composed HDR scene. Exposure meters that image before motion and lens effects. Bloom uses the image after those effects, and tone mapping and display antialiasing precede the UI. The renderer copies prepass depth when a visibility or shadow pass needs it. Deterministic direct lighting skips the denoiser, and zero-strength bloom skips its pyramid.

| Feature | Setting | Needs | What it does |
| --- | --- | --- | --- |
| Order-independent transparency | `orderIndependentTransparency` | GL 4.0 per-attachment blending | Eligible blended surfaces accumulate into a shared weighted layer. The engine composites it before the depth-ordered refraction, additive draws and particles. |
| Spatial upscaling | `upscaler = Spatial` with `renderScale < 1` | none | Edge-adaptive Lanczos-style upsampling to display resolution. When temporal AA is active, it resolves history at render resolution first. Sharpening and residual edge smoothing run at display resolution. |
| Frame interpolation | `frameInterpolation` | the full scene path (not the minimal frame) | `Renderer::presentInterpolated(t)` warps the last two rendered frames with motion vectors. Motion larger than a surface's screen size and newly revealed surfaces fall back to the latest frame. |
| A-trous denoiser | `denoiser = ATrous` | `stochasticLighting` | SVGF-style temporal moments with three variance-guided wavelet passes on the stochastic direct light. |
| Filmic tone mapping | `toneMapper = Filmic` | none | Added beside ACES, Reinhard and Neutral. Bloom, auto exposure and TAA already existed. |
| Subsurface scattering | `subsurfaceScattering` (quality) | none | `Material::subsurface`, `subsurfaceRadius`, `subsurfaceColor`. Wrap lighting and sun transmittance in the forward shader, then a separable depth-aware blur of lit surfaces. |
| Reservoir light sampling | `reservoirLighting` | `stochasticLighting`, no MSAA, 18 texture units | Temporal reservoir resampling of tile lights (ReSTIR DI without a visibility ray). Raises the light budget to 8,192 and the tile capacity to 512. |
| GPU-driven culling | `gpuDrivenRendering` | GL 4.3 compute, SSBO, indirect draws, base instance | A compute pass culls indexed and non-indexed instances into the shared instance buffer and writes one indirect draw per batch. LOD meshes use the CPU order. |
| Meshlet culling | `meshletCulling` (needs `gpuDrivenRendering`) | as above | Opaque meshes of 512 or more triangles are cut into 64-triangle clusters. Compute tests each instance-cluster pair against the frustum and a backface cone, then draws the survivors indirectly. Backface cones require `Draw::closedMesh` and a uniformly scaled, outward-wound shell. Shadow passes use frustum culling. |
| Bindless materials | `bindlessTextures` | `ARB_bindless_texture` | Four material maps are read through resident 64-bit handles in a shader variant. Textures are snapshotted into private mipmapped copies, so the source texture's streaming never invalidates a handle; streamed or pixel-less textures stay on bound units. Output matches the bound-unit path. |
| Ray-traced sun shadows | `worldRayShadows` | `ReflectionBox` proxies, 19 texture units | Any-hit traversal of the proxy BVH writes a sun visibility mask after the depth prepass. Proxies cast toward the sun. They fade in outside the mapped cascades and respect `Material::receiveShadow`. |
| Strand hair | `Renderer::hair` | none | Camera-facing ribbons per strand segment, Marschner R/TT/TRT lobes, full G-buffer output, dithered sub-pixel coverage. Pass a stable `objectId` for motion vectors. |
| Multi-bounce GI | `multiBounceIllumination` | `ScreenSpace` or `Hybrid` GI, 18 texture units | The screen-space gather also samples last frame's filtered bounce at each sample, so indirect light accumulates over frames. Each bounce keeps at most `.32 x albedo` of the light it receives, so the loop settles. History is sampled at the same screen position; fast camera motion smears the extra bounces for a frame. |
| World radiance volume | `worldIllumination` | `ScreenSpace` or `Hybrid` GI, nonzero `illuminationQuality`, 18 texture units, `Capabilities::volumeTargets` | A 64-voxel cube follows the camera (voxel edge = `viewDistance / 160` m, clamped to 0.25-1 m). Every frame one in nine screen pixels adds its lit colour to the voxel containing it; voxels hold premultiplied radiance and occupancy and fade with a 5 s time constant when unseen. The indirect gather marches cosine-distributed rays through the volume (2-10 rays, 12-16 steps by quality) instead of the screen-space gather, so a wall that left the view still lights the floor. The volume feeds on its own lit output, which gives further bounces and settles because each bounce multiplies by albedo below one. |
| Screen-space refraction | `screenSpaceRefraction`, `Material::glassIOR`, `Material::glassThickness` | 20 texture units | Each refracting draw takes a mipmapped snapshot of the scene composited so far, including ordered glass and particles behind it. A thin-slab model shifts the sample using the refractive index and thickness. Roughness frosts the snapshot through the mip chain. Zero thickness selects ordinary blending. |
| Visibility buffer | `visibilityBuffer` | no MSAA | After the depth prepass the opaque draws are redrawn with an equal depth test into an RGBA32UI target: batch, instance within the batch and triangle. `Renderer::pick(x, y)` reads one texel and rebuilds the hit from the pixel ray: position, barycentric weights, normal, uv, colour, the mesh level (LOD) that was drawn. Shading stays forward; the pass costs one extra opaque geometry draw. It works beside GPU-driven culling because it always draws from the CPU-ordered list. |
| Paged sun shadows | `pagedShadows` | none | Each sun cascade is a camera-centred clipmap of 8 x 8 pages whose origin moves in whole pages. Pages whose casters did not change survive; scrolling copies the overlap through a scratch depth and redraws only pages that entered; casters that appeared, moved, changed level of detail or animate redraw the pages they touch with a cropped projection. An incrementally updated frame matches a full redraw exactly. |

`Statistics` reports what ran: `orderIndependentTransparency`, `spatialUpscaling`, `interpolatedFrames`, `atrousDenoiser`, `subsurfaceScattering`, `reservoirLighting`, `gpuDrivenBatches/Instances/Passes`, `indirectDraws`, `meshletBatches/Tested/Culled` (the last needs `gpuProfiling`), `bindlessBatches`, `rayTracedShadows`, `hairGrooms/Segments`, `multiBounceIllumination`, `worldIllumination`, `refractedGlassBatches`, `visibilityDraws/Batches`, `pagedShadows`, `shadowPagesRendered/Reused`.

## Known limits

- Reservoir lighting is biased (no MIS between candidates) and, for 128 or fewer lights per tile, the exact sampler is already low-noise; its value is scalability. The extra reservoir target costs RGBA32F per pixel.
- Bindless snapshots duplicate texture memory. GPU-driven batches do not merge compatible materials the way the CPU shadow path does.
- Meshlet culling is a single flat level: no cluster hierarchy, no streaming, no software rasterizer.
- Ray-traced shadows do not trace the mesh scene, and no refraction ray is traced.
- Multi-bounce GI stays screen-space: surfaces off screen contribute nothing.
- The world radiance volume only learns surfaces the camera has seen. It cannot tell observed empty space from unobserved space, so it forgets moving objects only as the 5 s fade runs out; voxels are metres across, so contact-scale bleeding is coarser than the screen-space gather it replaces. It does not trace the mesh scene or use distance fields.
- Refraction is a thin-slab approximation of a single interface pair, not a ray through the pane's mesh. Set `glassThickness` per material; the default is 4 cm. The snapshot costs one fullscreen copy and mip generation per glass batch.
- The visibility buffer covers opaque submitted draws only: sky, terrain, scatter, hair and blended or alpha-masked surfaces report no hit. Wind, water, tire and panel-damage displacement are not reproduced in the rebuilt position. It needs the CPU-ordered draw list and so redraws geometry even when GPU-driven culling is on.
- Paged shadows need a larger cascade than a frustum-fit one (the box must hold the farthest frustum corner from the camera), so texels are roughly 40-50% coarser at the same shadow quality. Terrain and scatter redraw the whole atlas every frame, and `Statistics::pagedShadows` then reports false. Local light shadows are unchanged. The cascade extent follows the field of view, so changing it redraws all pages.

## Not implemented

These requests are reported, not faked. `Capabilities` exposes the facts a caller needs.

| Feature | State |
| --- | --- |
| Mesh shaders | `meshShaderExtension` reports whether the driver advertises `GL_NV_mesh_shader` or `GL_EXT_mesh_shader`. `meshShaders` is always false; meshlet culling uses compute and indirect draws instead. |
| Hardware ray tracing | `rayTracingExtension` reports `GL_NV_ray_tracing` or `GL_EXT_ray_tracing`; `hardwareRayTracing` stays false. Tracing is fragment-shader traversal of the `ReflectionBox` BVH. |
| DLSS / XeSS / FSR SDKs, learned frame generation | `vendorUpscaling` and `frameGeneration` stay false. Only the spatial upscaler and motion-vector interpolation above exist. |
| Neural radiance caching | No network inference runs. |
| Deferred shading from the visibility buffer | The buffer exists for picking and attribute reconstruction; there is no material resolve pass, so geometry is not decoupled from shading. |
| Sparse virtual shadow maps | Pages are a fixed 8 x 8 grid per cascade with no residency feedback, no mip-style page levels beyond the cascades and no local-light shadow pages. |
| Virtualized geometry | Meshlet culling and LOD selection by projected error exist; per-pixel micro-polygon streaming does not. |
| Distance-field or probe-cascade GI | The world radiance volume is fed from the screen and ray-marched; there is no signed distance field, hardware trace or Lumen-style surface cache. |
