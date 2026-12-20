# The native compiler uses the Windows SDK on the build host. Cross builds
# without a Windows emulator can still use the previous system compiler path.
set(_runtime OFF)
if(CMAKE_CROSSCOMPILING AND NOT CMAKE_CROSSCOMPILING_EMULATOR)
    set(_runtime ON)
endif()
option(JSD_DX11_RUNTIME_COMPILER "Use the compatibility shader compiler on the target" ${_runtime})
if(JSD_DX11_RUNTIME_COMPILER)
    configure_file(src/dx11/shader_source.hpp.in "${JSD_DX11_GENERATED}/shader_source.hpp" @ONLY)
    return()
endif()
file(CONFIGURE OUTPUT "${JSD_DX11_GENERATED}/render.hlsl" CONTENT "@JSD_DX11_HLSL@" @ONLY)
add_executable(jsd-build-dxbc tools/build_dxbc.cpp)
target_compile_features(jsd-build-dxbc PRIVATE cxx_std_20)
target_link_libraries(jsd-build-dxbc PRIVATE d3dcompiler)
set_target_properties(jsd-build-dxbc PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${JSD_DX11_GENERATED}/host")
set(_dxbc_outputs)
foreach(_entry overlayVs sceneVs shadowVs screenVs resolveVs overlayPs scenePs shadowPs skyPs resolvePs)
    if(_entry MATCHES "Vs$")
        set(_profile vs_5_0)
    else()
        set(_profile ps_5_0)
    endif()
    set(_output "${_entry}.${_profile}.dxbc")
    add_custom_command(OUTPUT "${JSD_DX11_GENERATED}/${_output}"
        COMMAND jsd-build-dxbc "${_entry}" "${_profile}" "${_output}"
        DEPENDS jsd-build-dxbc "${JSD_DX11_GENERATED}/render.hlsl"
        WORKING_DIRECTORY "${JSD_DX11_GENERATED}" VERBATIM)
    list(APPEND _dxbc_outputs "${JSD_DX11_GENERATED}/${_output}")
endforeach()
set(_header "${JSD_DX11_GENERATED}/dx11_shaders.hpp")
add_custom_command(OUTPUT "${_header}"
    COMMAND "${JSD_GUARD_PYTHON}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_dxil.py" --dxbc "${_header}" ${_dxbc_outputs}
    DEPENDS ${_dxbc_outputs} "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_dxil.py"
    VERBATIM)
add_custom_target(jsd-dx11-shaders DEPENDS "${_header}")
