# Exact-source patch: refuse drift, accept an already patched source unchanged.
if(NOT DEFINED SOURCE_DIR)
  message(FATAL_ERROR "Jolt patch requires SOURCE_DIR")
endif()
find_package(Git REQUIRED QUIET)
# Do not inherit the caller's repository/index or discover the parent checkout.
# This patches the extracted dependency only; it never stages repository files.
set(command "${CMAKE_COMMAND}" -E env --unset=GIT_DIR --unset=GIT_WORK_TREE
  --unset=GIT_INDEX_FILE "GIT_CEILING_DIRECTORIES=${SOURCE_DIR}" "GIT_CONFIG_COUNT=0"
  "${GIT_EXECUTABLE}" -c core.autocrlf=false -c core.eol=lf apply --whitespace=error-all)
function(patch_source relative name original patched mode)
  set(source "${SOURCE_DIR}/Jolt/${relative}")
  set(patch "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../third_party/patches/${name}.patch")
  file(SHA256 "${source}" actual)
  if(actual STREQUAL patched)
    return()
  endif()
  if(NOT actual STREQUAL original)
    message(FATAL_ERROR "Jolt ${relative} differs from both pinned hashes: ${actual}")
  endif()
  set(options "")
  if(mode STREQUAL "check")
    set(options --check)
  endif()
  execute_process(COMMAND ${command} ${options} "${patch}" WORKING_DIRECTORY "${SOURCE_DIR}"
    RESULT_VARIABLE result ERROR_VARIABLE error)
  if(NOT result EQUAL 0)
    message(FATAL_ERROR "Jolt ${name} ${mode} failed: ${error}")
  endif()
  if(mode STREQUAL "apply")
    file(SHA256 "${source}" actual)
    if(NOT actual STREQUAL patched)
      message(FATAL_ERROR "Jolt ${name} output hash mismatch: ${actual}")
    endif()
  endif()
endfunction()

# Check every affected source before writing any changes in an existing cache.
foreach(mode IN ITEMS check apply)
  patch_source("Physics/Vehicle/TrackedVehicleController.cpp" jolt-tracked-radius
    780ab68e1be031d6fbffa28ce1d1470b0959fd96c55642c3b1a26704c6743e43
    9cafb484b3cdf485c0d0e0992bc3317894c691997587b7c679c2e5348fba0e06 ${mode})
  patch_source("Physics/Collision/Shape/MeshShape.cpp" jolt-mesh-decoded-bounds
    6f2ac4774d069e436b05ac2fbf8362b4d99421bd070e33abd64c4df1b550c10b
    aa937949608b247e2e416517f29f59528cfb2aef7d4b1eb2287ff5d540b2fd6c ${mode})
  patch_source("Geometry/EPAPenetrationDepth.h" jolt-cast-separating-plane
    a2e8dff0b05cc083b047f6797f9421b6c643e12724499992a15e28044c60c80e
    b0eacb387ee54f9b885acd22d103660ef987b098618e391c1d954c3eb0d27980 ${mode})
endforeach()
