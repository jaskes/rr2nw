# Exact-source patch: refuse drift, accept an already patched source unchanged.
if(NOT DEFINED SOURCE_DIR)
  message(FATAL_ERROR "Jolt patch requires SOURCE_DIR")
endif()
set(source "${SOURCE_DIR}/Jolt/Physics/Vehicle/TrackedVehicleController.cpp")
set(patch "${CMAKE_CURRENT_LIST_DIR}/../third_party/patches/jolt-tracked-radius.patch")
set(original "780ab68e1be031d6fbffa28ce1d1470b0959fd96c55642c3b1a26704c6743e43")
set(patched "9cafb484b3cdf485c0d0e0992bc3317894c691997587b7c679c2e5348fba0e06")
file(SHA256 "${source}" actual)
if(actual STREQUAL patched)
  return()
endif()
if(NOT actual STREQUAL original)
  message(FATAL_ERROR "Jolt tracked source differs from both pinned hashes: ${actual}")
endif()
find_package(Git REQUIRED QUIET)
# Do not inherit the caller's repository/index or discover the parent checkout.
# This patches the extracted dependency only; it never stages repository files.
set(command "${CMAKE_COMMAND}" -E env --unset=GIT_DIR --unset=GIT_WORK_TREE
  --unset=GIT_INDEX_FILE "GIT_CEILING_DIRECTORIES=${SOURCE_DIR}" "GIT_CONFIG_COUNT=0"
  "${GIT_EXECUTABLE}" -c core.autocrlf=false -c core.eol=lf apply --whitespace=error-all)
execute_process(COMMAND ${command} --check "${patch}" WORKING_DIRECTORY "${SOURCE_DIR}"
  RESULT_VARIABLE checked ERROR_VARIABLE error)
if(NOT checked EQUAL 0)
  message(FATAL_ERROR "Pinned Jolt patch check failed: ${error}")
endif()
execute_process(COMMAND ${command} "${patch}" WORKING_DIRECTORY "${SOURCE_DIR}"
  RESULT_VARIABLE applied ERROR_VARIABLE error)
if(NOT applied EQUAL 0)
  message(FATAL_ERROR "Pinned Jolt patch failed: ${error}")
endif()
file(SHA256 "${source}" actual)
if(NOT actual STREQUAL patched)
  message(FATAL_ERROR "Jolt patch output hash mismatch: ${actual}")
endif()
