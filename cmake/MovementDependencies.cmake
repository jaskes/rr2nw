include(FetchContent)

# Keep upstream build policy inside this function/subdirectory. In particular,
# Jolt must not change the legacy engine's CRT, FP mode, ISA or C++ standard.
function(rr2nw_add_movement_dependencies)
  # Recast 1.6 predates CMP0077; retain our normal-variable options when its
  # cmake_minimum_required resets policies in the upstream subdirectory.
  set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
  set(BUILD_SHARED_LIBS OFF)
  set(OVERRIDE_CXX_FLAGS OFF)
  set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF)
  set(DOUBLE_PRECISION ON)
  set(CROSS_PLATFORM_DETERMINISTIC ON)
  set(INTERPROCEDURAL_OPTIMIZATION OFF)
  set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF)
  set(ENABLE_ALL_WARNINGS OFF)
  set(ENABLE_INSTALL OFF)
  set(ENABLE_OBJECT_STREAM OFF)
  set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF)
  set(PROFILER_IN_DEBUG_AND_RELEASE OFF)
  foreach(feature SSE4_1 SSE4_2 AVX AVX2 AVX512 LZCNT TZCNT F16C FMADD)
    set(USE_${feature} OFF)
  endforeach()
  foreach(backend DX12 VK MTL CPU_COMPUTE)
    set(JPH_USE_${backend} OFF)
  endforeach()
  foreach(example UNIT_TESTS HELLO_WORLD PERFORMANCE_TEST SAMPLES VIEWER)
    set(TARGET_${example} OFF)
  endforeach()
  FetchContent_Declare(rr2nw_jolt
    URL https://codeload.github.com/jrouwe/JoltPhysics/zip/cf16769bb0ede9c45d57d06068ff0689e9702f5c
    URL_HASH SHA256=f612cdaca369a5ba75bb08819486d2f62703f224a17e0c10d4846e4f4105a549
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
    SOURCE_SUBDIR Build
  )
  set(RECASTNAVIGATION_DEMO OFF)
  set(RECASTNAVIGATION_TESTS OFF)
  set(RECASTNAVIGATION_EXAMPLES OFF)
  # Dense retail tiles exceed the 512-poly limit left by 8192 tile slots in a
  # 32-bit reference. Keep the Win32 process and use Detour's native 64-bit IDs;
  # PUBLIC DT_POLYREF64 propagates the matching ABI to every consumer.
  set(RECASTNAVIGATION_DT_POLYREF64 ON)
  FetchContent_Declare(rr2nw_recast
    URL https://codeload.github.com/recastnavigation/recastnavigation/zip/b4554541b658630816dba41466eb1cefb624519e
    URL_HASH SHA256=aed8eb0666f9dc1177ad48a0b61b3147c9524897c3f40a3e6a9c06a95b16d5af
    DOWNLOAD_EXTRACT_TIMESTAMP FALSE
  )
  FetchContent_MakeAvailable(rr2nw_jolt rr2nw_recast)
  include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/RecastPatches.cmake")
  rr2nw_patch_recast_source("${rr2nw_recast_SOURCE_DIR}" "${rr2nw_recast_BINARY_DIR}"
    RecastMesh.cpp recast-polygon-merge
    "c1dab1383688cf37398abad47e6897a29e17ae2a00b1d20dc8f95126b1a8725a"
    "cbf32b30b0bfa476b7339621871e66afaf83721800926303b268b168c06960e6")
  rr2nw_patch_recast_source("${rr2nw_recast_SOURCE_DIR}" "${rr2nw_recast_BINARY_DIR}"
    RecastMeshDetail.cpp recast-detail-samples
    "b1fe99540334134a6307ab3c013dcc5c6b5f9ed41309137b7a8635ebcea1ed20"
    "586a4c333eee4a1bd2f2525d0b7ebf58232f2f497ff95d49eb8ec063da72534e")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ApplyJoltPatch.cmake"
    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../third_party/patches/jolt-tracked-radius.patch"
    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../third_party/patches/jolt-mesh-decoded-bounds.patch"
    "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../third_party/patches/jolt-cast-separating-plane.patch"
    "${rr2nw_jolt_SOURCE_DIR}/Jolt/Geometry/EPAPenetrationDepth.h"
    "${rr2nw_jolt_SOURCE_DIR}/Jolt/Physics/Collision/Shape/MeshShape.cpp"
    "${rr2nw_jolt_SOURCE_DIR}/Jolt/Physics/Vehicle/TrackedVehicleController.cpp")
  # Validate/apply on every configure, including an already populated cache.
  execute_process(COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${rr2nw_jolt_SOURCE_DIR}"
    -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ApplyJoltPatch.cmake"
    RESULT_VARIABLE patch_result)
  if(NOT patch_result EQUAL 0)
    message(FATAL_ERROR "Pinned Jolt corrections could not be applied")
  endif()
endfunction()

rr2nw_add_movement_dependencies()
