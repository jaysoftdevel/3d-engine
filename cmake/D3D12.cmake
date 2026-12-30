# Windows uses DXC at build time and links the native D3D12 runtime.
set(JSD_DXC "" CACHE FILEPATH "DXC compiler for the native Direct3D 12 shaders")
if(NOT JSD_DXC)
    find_program(_jsd_dxc NAMES dxc dxc.exe HINTS "$ENV{WindowsSdkVerBinPath}/x64" "$ENV{WindowsSdkDir}/bin/$ENV{WindowsSDKVersion}/x64")
    if(NOT _jsd_dxc)
        file(GLOB _jsd_sdk_dxc "$ENV{ProgramFiles\(x86\)}/Windows Kits/10/bin/*/x64/dxc.exe")
        list(SORT _jsd_sdk_dxc COMPARE NATURAL ORDER DESCENDING)
        if(_jsd_sdk_dxc)
            list(GET _jsd_sdk_dxc 0 _jsd_dxc)
        endif()
    endif()
    if(NOT _jsd_dxc)
        message(FATAL_ERROR "Native Direct3D 12 requires DXC with Shader Model 6.6 support. Set -DJSD_DXC=/path/to/dxc.exe or add DXC from the Windows SDK to PATH.")
    endif()
    set(JSD_DXC "${_jsd_dxc}" CACHE FILEPATH "DXC compiler for the native Direct3D 12 shaders" FORCE)
endif()
if(NOT EXISTS "${JSD_DXC}")
    message(FATAL_ERROR "JSD_DXC does not point to an existing compiler: ${JSD_DXC}")
endif()

set(_jsd_default_agility "$ENV{JSD_D3D12_AGILITY_ROOT}")
if(NOT _jsd_default_agility AND CMAKE_HOST_WIN32)
    set(_jsd_nuget "$ENV{NUGET_PACKAGES}")
    if(NOT _jsd_nuget)
        set(_jsd_nuget "$ENV{USERPROFILE}/.nuget/packages")
    endif()
    set(_jsd_agility_cache "${_jsd_nuget}/microsoft.direct3d.d3d12/1.621.0")
    if(EXISTS "${_jsd_agility_cache}/build/native/bin/x64/D3D12Core.dll")
        set(_jsd_default_agility "${_jsd_agility_cache}")
    endif()
endif()
set(JSD_D3D12_AGILITY_ROOT "${_jsd_default_agility}" CACHE PATH
    "Extracted Microsoft.Direct3D.D3D12 1.621.0 retail NuGet package")
if(JSD_D3D12_AGILITY_ROOT)
    set(_agility_manifest "${JSD_D3D12_AGILITY_ROOT}/Microsoft.Direct3D.D3D12.nuspec")
    set(_agility_runtime "${JSD_D3D12_AGILITY_ROOT}/build/native/bin/x64/D3D12Core.dll")
    if(NOT EXISTS "${_agility_manifest}" OR NOT EXISTS "${_agility_runtime}" OR
       NOT EXISTS "${JSD_D3D12_AGILITY_ROOT}/LICENSE.txt")
        message(FATAL_ERROR "JSD_D3D12_AGILITY_ROOT must contain the complete x64 Agility 1.621.0 package and license.")
    endif()
    file(READ "${_agility_manifest}" _agility_metadata)
    if(NOT _agility_metadata MATCHES "<version>1[.]621[.]0</version>")
        message(FATAL_ERROR "The configured renderer expects Agility 1.621.0 (D3D12SDKVersion 621).")
    endif()
    message(STATUS "Native Direct3D 12 uses Agility SDK 1.621.0 from ${JSD_D3D12_AGILITY_ROOT}")
else()
    message(STATUS "Native Direct3D 12 uses the Windows system runtime. Set JSD_D3D12_AGILITY_ROOT for Agility 1.621.0.")
endif()

function(jsd_use_d3d12_runtime target)
    if(JSD_D3D12_AGILITY_ROOT)
        target_sources(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../src/dx12/agility.cpp")
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:${target}>/D3D12"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${JSD_D3D12_AGILITY_ROOT}/build/native/bin/x64/D3D12Core.dll" "$<TARGET_FILE_DIR:${target}>/D3D12/D3D12Core.dll"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${JSD_D3D12_AGILITY_ROOT}/LICENSE.txt" "$<TARGET_FILE_DIR:${target}>/D3D12/AGILITY-LICENSE.txt"
            VERBATIM)
    endif()
    jsd_use_dlss_runtime(${target})
endfunction()

set(JSD_DX12_GENERATED "${CMAKE_CURRENT_BINARY_DIR}/generated/dx12")
set(_jsd_shader_sources "${CMAKE_CURRENT_SOURCE_DIR}/src/dx12")
set(_jsd_scene_includes
    "${_jsd_shader_sources}/dlss.hlsli"
    "${_jsd_shader_sources}/shaders/scene_dxr.hlsli"
    "${_jsd_shader_sources}/shaders/scene_hiz.hlsli"
    "${_jsd_shader_sources}/shaders/shadow_bounds.inc"
    "${_jsd_shader_sources}/shaders/display_transfer.inc"
    "${_jsd_shader_sources}/shaders/diagonal_coverage.inc"
    "${_jsd_shader_sources}/shaders/bloom_optics.inc"
    "${_jsd_shader_sources}/shaders/lens_diffusion.inc"
    "${_jsd_shader_sources}/shaders/material_response.inc"
    "${_jsd_shader_sources}/shaders/bloom_threshold.inc"
    "${_jsd_shader_sources}/shaders/light_distribution.inc"
    "${_jsd_shader_sources}/shaders/lamp_optics.inc"
    "${_jsd_shader_sources}/shaders/spark_profile.inc"
    "${_jsd_shader_sources}/shaders/celestial_model.inc"
    "${_jsd_shader_sources}/shaders/surface_weather.inc"
    "${_jsd_shader_sources}/shaders/emission_filter.inc"
    "${_jsd_shader_sources}/shaders/scene_fog.hlsli"
    "${_jsd_shader_sources}/shaders/scene_inputs.hlsli"
    "${_jsd_shader_sources}/shaders/irradiance_atlas.hlsli"
    "${_jsd_shader_sources}/shaders/scene_lighting.hlsli"
    "${_jsd_shader_sources}/shaders/scene_materials.hlsli"
    "${_jsd_shader_sources}/shaders/scene_particles.hlsli"
    "${_jsd_shader_sources}/shaders/scene_post.hlsli"
    "${_jsd_shader_sources}/shaders/scene_exposure.hlsli"
    "${_jsd_shader_sources}/shaders/scene_occlusion.hlsli"
    "${_jsd_shader_sources}/shaders/scene_reflections.hlsli"
    "${_jsd_shader_sources}/shaders/reflection_reach.inc"
    "${_jsd_shader_sources}/shaders/scene_sky.hlsli"
    "${_jsd_shader_sources}/shaders/scene_surface.hlsli"
    "${_jsd_shader_sources}/shaders/scene_vertices.hlsli"
    "${_jsd_shader_sources}/shaders/scene_temporal.hlsli")
function(jsd_dxil file entry profile)
    set(_defines)
    if(ARGC GREATER 4)
        list(APPEND _defines -D "${ARGV4}")
    endif()
    if(ARGC GREATER 3)
        set(_symbol "${ARGV3}")
    else()
        set(_symbol "${entry}")
    endif()
    set(_result "${JSD_DX12_GENERATED}/${_symbol}.dxil")
    set(_dependencies "${_jsd_shader_sources}/${file}" "${_jsd_shader_sources}/shaders/hdr10.hlsli")
    if(file STREQUAL "scene.hlsl")
        list(APPEND _dependencies ${_jsd_scene_includes})
    endif()
    add_custom_command(OUTPUT "${_result}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${JSD_DX12_GENERATED}"
        COMMAND "${JSD_DXC}" -nologo -HV 2021 -WX -O3 -T "${profile}" -E "${entry}"
            ${_defines} -Fo "${_result}" "${_jsd_shader_sources}/${file}"
        DEPENDS ${_dependencies}
        VERBATIM)
    set(_jsd_dxil_files ${_jsd_dxil_files} "${_result}" PARENT_SCOPE)
endfunction()

foreach(_entry sceneVs shadowVs solidShadowVs fullscreenVs particleVs motionVs solidMotionVs solidDepthVs)
    jsd_dxil(scene.hlsl ${_entry} vs_6_6)
endforeach()
foreach(_entry dlssMotionPs dlssPublishPs scenePs sceneMaskPs shadowPs cameraDepthPs skyPs bloomPrefilterPs bloomPs resolvePs particlePs motionPs motionMaskPs temporalPs motionResolvePs
        reflectionSurfacePs reflectionSurfaceMaskPs screenReflectionPs compositeReflectionPs reduceReflectionDepthPs
        luminanceTilesPs exposureMeterPs ambientOcclusionPs compositeOcclusionPs
        temporalScenePs temporalSceneMaskPs temporalReflectionSurfacePs temporalReflectionSurfaceMaskPs)
    jsd_dxil(scene.hlsl ${_entry} ps_6_6)
endforeach()
# Keep ordinary pixel shaders free of any inline ray-query requirements.
foreach(_entry scenePs sceneMaskPs reflectionSurfacePs reflectionSurfaceMaskPs screenReflectionPs
        temporalScenePs temporalSceneMaskPs temporalReflectionSurfacePs temporalReflectionSurfaceMaskPs)
    jsd_dxil(scene.hlsl ${_entry} ps_6_6 "dxr_${_entry}" JSD_DXR=1)
endforeach()
jsd_dxil(scene.hlsl integrateFogCs cs_6_6)
jsd_dxil(scene.hlsl ambientOcclusionCs cs_6_6)
jsd_dxil(scene.hlsl particleSetupCs cs_6_6)
jsd_dxil(scene.hlsl shadowBoundsCs cs_6_6 shadowBoundsCs JSD_HIZ=1)
jsd_dxil(scene.hlsl reduceReflectionDepthCs cs_6_6 reduceReflectionDepthCs JSD_HIZ=1)
jsd_dxil(ui.hlsl uiVs vs_6_6)
jsd_dxil(ui.hlsl uiImageVs vs_6_6)
jsd_dxil(ui.hlsl uiPs ps_6_6)
if(JSD_D3D12_AGILITY_ROOT)
    jsd_dxil(scene.hlsl resolvePs ps_6_10 resolvePs610)
endif()
set(JSD_DX12_SHADERS "${JSD_DX12_GENERATED}/dx12_shaders.hpp")
add_custom_command(OUTPUT "${JSD_DX12_SHADERS}"
    COMMAND "${JSD_GUARD_PYTHON}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_dxil.py" "${JSD_DX12_SHADERS}" ${_jsd_dxil_files}
    DEPENDS ${_jsd_dxil_files} "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_dxil.py"
    VERBATIM)
add_custom_target(jsd-dx12-shaders DEPENDS "${JSD_DX12_SHADERS}")
