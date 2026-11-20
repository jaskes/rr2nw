include(${PROJECT_SOURCE_DIR}/cmake/MovementDependencies.cmake)

add_library(rr2nw_world_geometry STATIC ../physics/LegacyTerrain.cpp ../physics/WorldGeometry.cpp)
target_compile_features(rr2nw_world_geometry PUBLIC cxx_std_17)
target_include_directories(rr2nw_world_geometry PUBLIC ../physics)
if(MSVC)
  target_compile_options(rr2nw_world_geometry PRIVATE /W4 /permissive- /fp:precise)
endif()

add_executable(rr2nw_scene_geometry_admission SceneGeometryAdmission.cpp SceneGeometryProbe.cpp RetailMotionAdmission.cpp)
target_compile_features(rr2nw_scene_geometry_admission PRIVATE cxx_std_17)
add_library(rr2nw_scene_geometry_adapter STATIC ../runtime/LegacySceneGeometry.cpp)
target_link_libraries(rr2nw_scene_geometry_adapter PUBLIC rr2nw_world_geometry rr2nw_recovered_drawable_scene_runtime)
target_compile_definitions(rr2nw_scene_geometry_adapter PRIVATE
  __NT__ _CRT_NONSTDC_NO_WARNINGS _CRT_SECURE_NO_WARNINGS)
target_link_libraries(rr2nw_scene_geometry_admission PRIVATE rr2nw_scene_geometry_adapter Jolt Psapi)
target_compile_definitions(rr2nw_scene_geometry_admission PRIVATE
  __NT__ _CRT_NONSTDC_NO_WARNINGS _CRT_SECURE_NO_WARNINGS)
if(MSVC)
  target_compile_options(rr2nw_scene_geometry_adapter PRIVATE /W4 /permissive- /wd4081 /fp:precise)
  target_compile_options(rr2nw_scene_geometry_admission PRIVATE /W4 /permissive- /wd4081 /fp:precise)
endif()

add_executable(rr2nw_movement_admission MovementAdmission.cpp TerrainDecoderAdmission.cpp)
target_compile_features(rr2nw_movement_admission PRIVATE cxx_std_17)
target_link_libraries(rr2nw_movement_admission PRIVATE Jolt Recast Detour rr2nw_world_geometry)
if(MSVC)
  target_compile_options(rr2nw_movement_admission PRIVATE /W4 /permissive- /fp:precise)
endif()

add_executable(rr2nw_live_profile_admission LiveProfileAdmission.cpp LiveProfilePeople.cpp
  LiveProfileTank.cpp AnimatedGeometryAdmission.cpp)
target_compile_features(rr2nw_live_profile_admission PRIVATE cxx_std_17)
target_link_libraries(rr2nw_live_profile_admission PRIVATE rr2nw_recovered_game_services_runtime)
target_compile_definitions(rr2nw_live_profile_admission PRIVATE
  __NT__ _CRT_NONSTDC_NO_WARNINGS _CRT_SECURE_NO_WARNINGS)
if(MSVC)
  target_compile_options(rr2nw_live_profile_admission PRIVATE /W4 /permissive- /wd4081 /fp:precise)
endif()
if(BUILD_TESTING)
  add_test(NAME movement-backend-admission COMMAND rr2nw_movement_admission)
  set_tests_properties(movement-backend-admission PROPERTIES TIMEOUT 60 LABELS movement)
endif()
