# Keep the matching SDL DLL beside the engine and its tests, including after an incremental build.
if(WIN32)
 set(_jsd_runtime_dir "$<TARGET_FILE_DIR:jsd-game-engine>")
 add_custom_target(jsd-windows-runtime
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${_jsd_runtime_dir}"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:SDL2::SDL2>" "${_jsd_runtime_dir}"
  VERBATIM)
 add_dependencies(jsd-game-engine jsd-windows-runtime)
 get_property(_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
 foreach(_target IN LISTS _targets)
  get_target_property(_type ${_target} TYPE)
  if(_type STREQUAL "EXECUTABLE")
   add_dependencies(${_target} jsd-windows-runtime)
  endif()
 endforeach()
endif()
