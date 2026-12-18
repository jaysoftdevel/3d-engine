# The SDK is supplied by the developer. Never download NGX or assign a
# shared NVIDIA application ID. The project owns its stable NGX GUID.
set(JSD_DLSS_ROOT "$ENV{JSD_DLSS_ROOT}" CACHE PATH "Root of the optional official NVIDIA DLSS SDK")
set(JSD_DLSS_PROJECT_ID "$ENV{JSD_DLSS_PROJECT_ID}" CACHE STRING "Unique NGX project GUID for this application")

function(jsd_enable_dlss objects shared static)
    if(NOT JSD_DLSS_ROOT)
        message(STATUS "DLSS disabled. Set JSD_DLSS_ROOT and JSD_DLSS_PROJECT_ID for NVIDIA NGX.")
        return()
    endif()
    if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR
       CMAKE_VS_PLATFORM_NAME MATCHES "[Aa][Rr][Mm]" OR CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|aarch64)$")
        message(FATAL_ERROR "The NVIDIA NGX backend requires an x64 Windows MSVC-compatible build.")
    endif()
    string(REGEX REPLACE "[a-fA-F0-9]" "X" guid "${JSD_DLSS_PROJECT_ID}")
    if(NOT guid STREQUAL "XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX" OR
       JSD_DLSS_PROJECT_ID STREQUAL "00000000-0000-0000-0000-000000000000")
        message(FATAL_ERROR "Supply this application's unique GUID in JSD_DLSS_PROJECT_ID (8-4-4-4-12 hexadecimal digits).")
    endif()

    # JSD uses the dynamic MSVC CRT. Only the matching NGX library is safe to link.
    set(sdk "${JSD_DLSS_ROOT}/lib/Windows_x86_64")
    set(libdir "${sdk}/x64")
    set(runtime "${sdk}/rel/nvngx_dlss.dll")
    set(library "${libdir}/nvsdk_ngx_d.lib")
    foreach(item "${JSD_DLSS_ROOT}/include/nvsdk_ngx.h" "${JSD_DLSS_ROOT}/include/nvsdk_ngx_helpers.h"
                 "${library}" "${runtime}")
        if(NOT EXISTS "${item}" OR IS_DIRECTORY "${item}")
            message(FATAL_ERROR "The configured NVIDIA DLSS SDK is incomplete. Missing ${item}")
        endif()
        file(READ "${item}" signature LIMIT 48)
        if(signature MATCHES "^version https://git-lfs")
            message(FATAL_ERROR "Fetch the NVIDIA SDK's Git LFS content before building. Found a pointer at ${item}")
        endif()
    endforeach()

    set(enabled "$<NOT:$<CONFIG:Debug>>")
    set(debuglib "${libdir}/nvsdk_ngx_d_dbg_iterator2.lib")
    if(EXISTS "${debuglib}")
        set(enabled 1)
    else()
        message(STATUS "No matching /MDd NGX library. Debug builds will use engine TAA.")
    endif()
    target_include_directories(${objects} SYSTEM PRIVATE "${JSD_DLSS_ROOT}/include")
    target_compile_definitions(${objects} PRIVATE
        "$<${enabled}:JSD_HAS_DLSS=1>"
        "$<${enabled}:JSD_DLSS_PROJECT_ID=\"${JSD_DLSS_PROJECT_ID}\">"
        "$<${enabled}:JSD_DLSS_ENGINE_VERSION=\"${PROJECT_VERSION}\">")
    foreach(target ${shared} ${static})
        # Keep machine-specific SDK paths out of exported static targets.
        target_link_libraries(${target} PRIVATE
            "$<BUILD_INTERFACE:$<$<NOT:$<CONFIG:Debug>>:${library}>>"
            "$<INSTALL_INTERFACE:$<$<NOT:$<CONFIG:Debug>>:nvsdk_ngx_d>>")
        if(EXISTS "${debuglib}")
            target_link_libraries(${target} PRIVATE
                "$<BUILD_INTERFACE:$<$<CONFIG:Debug>:${debuglib}>>"
                "$<INSTALL_INTERFACE:$<$<CONFIG:Debug>:nvsdk_ngx_d_dbg_iterator2>>")
        endif()
    endforeach()
    set_property(GLOBAL PROPERTY JSD_DLSS_RUNTIME "${runtime}")
    set_property(GLOBAL PROPERTY JSD_DLSS_ENABLED "${enabled}")
    message(STATUS "NVIDIA DLSS Super Resolution enabled for Direct3D 12.")
endfunction()

function(jsd_use_dlss_runtime target)
    get_property(runtime GLOBAL PROPERTY JSD_DLSS_RUNTIME)
    if(runtime)
        get_property(enabled GLOBAL PROPERTY JSD_DLSS_ENABLED)
        # Deploy only the release runtime from the developer's SDK, next to the executable.
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "$<${enabled}:${CMAKE_COMMAND};-E;copy_if_different;${runtime};$<TARGET_FILE_DIR:${target}>/nvngx_dlss.dll>"
            COMMAND_EXPAND_LISTS VERBATIM)
    endif()
endfunction()
