# The GL build uses a native source catalogue generator and shaderc on the
# build host. No GLSL compiler library is linked or shipped with the game.
set(JSD_GL_SPIRV "AUTO" CACHE STRING "Compile built-in GLSL to OpenGL SPIR-V (AUTO, ON or OFF)")
set_property(CACHE JSD_GL_SPIRV PROPERTY STRINGS AUTO ON OFF)
if(NOT JSD_GL_SPIRV MATCHES "^(AUTO|ON|OFF)$")
    message(FATAL_ERROR "JSD_GL_SPIRV must be AUTO, ON or OFF")
endif()
if(JSD_GL_SPIRV STREQUAL "OFF")
    return()
endif()
find_library(JSD_SHADERC NAMES shaderc_shared shaderc libshaderc.so.1)
set(_builder "${CMAKE_CURRENT_SOURCE_DIR}/tools/build_spirv.py")
set(_supported 1)
if(JSD_SHADERC AND NOT CMAKE_CROSSCOMPILING)
    execute_process(COMMAND "${JSD_GUARD_PYTHON}" -B "${_builder}" "${JSD_SHADERC}"
        RESULT_VARIABLE _supported ERROR_VARIABLE _shaderc_error)
endif()
if(NOT _supported STREQUAL "0")
    if(JSD_GL_SPIRV STREQUAL "ON")
        message(FATAL_ERROR "OpenGL SPIR-V requires native build tools and a working libshaderc. Set JSD_SHADERC to the shared library. ${_shaderc_error}")
    endif()
    message(STATUS "Using GLSL with the driver program cache (native shaderc unavailable)")
    return()
endif()
message(STATUS "Cooking OpenGL SPIR-V with ${JSD_SHADERC}")
add_executable(jsd-gl-variants tools/gl_variants.cpp)
target_compile_features(jsd-gl-variants PRIVATE cxx_std_20)
target_include_directories(jsd-gl-variants PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
set(_gl_dir "${CMAKE_CURRENT_BINARY_DIR}/gl")
add_custom_command(OUTPUT "${_gl_dir}/gl_spirv.inc"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_gl_dir}"
    COMMAND "${JSD_GUARD_PYTHON}" -B "${_builder}" "${JSD_SHADERC}"
        --catalogue "$<TARGET_FILE:jsd-gl-variants>" --output "${_gl_dir}/gl_spirv.inc"
    DEPENDS jsd-gl-variants "${_builder}" "${JSD_SHADERC}"
    VERBATIM)
add_custom_target(jsd-gl-shaders DEPENDS "${_gl_dir}/gl_spirv.inc")
add_dependencies(jsd-engine-objects jsd-gl-shaders)
target_include_directories(jsd-engine-objects PRIVATE "${_gl_dir}")
set_property(SOURCE src/gl/shader_programs.cpp APPEND PROPERTY COMPILE_DEFINITIONS JSD_GL_SPIRV=1)
