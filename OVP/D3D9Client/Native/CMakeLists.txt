cmake_minimum_required(VERSION 3.24)
project(OrbiterNativeD3D9 LANGUAGES CXX)
find_package(SDL3 3.4 CONFIG REQUIRED)
find_package(Threads REQUIRED)
find_package(Freetype REQUIRED)
find_package(Fontconfig REQUIRED)
set(ORBITER_ENGINE_BUILD "" CACHE PATH "Matching native production engine build")
set(DXVK_ROOT "" CACHE PATH "DXVK Native installation prefix")
find_path(DXVK_HEADERS d3d9.h HINTS "${DXVK_ROOT}/include/dxvk" REQUIRED)
find_library(DXVK_D3D9 dxvk_d3d9 HINTS "${DXVK_ROOT}/lib" REQUIRED)
if(NOT EXISTS "${ORBITER_ENGINE_BUILD}/native-sdk/OrbiterNativeBuild.h")
    message(FATAL_ERROR "Configure against the matching native production SDK build")
endif()
set(shared "${CMAKE_CURRENT_SOURCE_DIR}/../../VulkanClient")
file(READ "${shared}/CockpitFont.png" font HEX)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${shared}/CockpitFont.png")
string(REGEX REPLACE "(..)" "0x\\1," font "${font}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/CockpitFontData.h"
     CONTENT "constexpr unsigned char cockpitFontPng[] = { @font@ };")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_program(VKD3D_COMPILER vkd3d-compiler REQUIRED)
set(effects ../shaders/D3D9Client.fx ../shaders/PBR.fx ../shaders/Mesh.fx
    ../shaders/Planet.fx ../shaders/Common.hlsl)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/CommunityShaders.h"
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/CompileShaders.py"
        "${VKD3D_COMPILER}" "${CMAKE_CURRENT_BINARY_DIR}/CommunityShaders.h"
    DEPENDS ../../OGLClient/shaders/OrbitalEarth.inc ../../../Src/Orbiter/Production/SceneLocalLights.inc CompileShaders.py VesselDiffuse.hlsl EarthTerrain.hlsl GroundShadow.hlsl ${effects} VERBATIM)
# Fusing the BC1 palette interpolation changes RGB565 rounding at mip boundaries.
set_source_files_properties(Bc1Mip.cpp PROPERTIES COMPILE_OPTIONS
    "$<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang,AppleClang>:-ffp-contract=off>")
add_library(D3D9Client MODULE ../../../Src/Orbiter/Production/FlightEffects.cpp "${shared}/SketchpadFont.cpp" Device.cpp OrbitalDepth.cpp CloudLayer.cpp MeshMipmaps.cpp Bc1Mip.cpp "${CMAKE_CURRENT_BINARY_DIR}/CommunityShaders.h" "${shared}/CockpitSketchpad.cpp"
    "${shared}/LegacyBodies.cpp" "${shared}/NativeInstrumentTarget.cpp" "${shared}/PanelGeometry.cpp" "${shared}/TextureData.cpp" "${shared}/OrbiterScene.cpp"
    "${shared}/RunwayTerrain.cpp" "${shared}/VesselPose.cpp" "${shared}/LinuxClient.cpp")
file(STRINGS "${ORBITER_ENGINE_BUILD}/native-sdk/OrbiterNativeBuild.h" native_cockpit
    REGEX "^#define ORBITER_BUILD_NATIVE_COCKPIT 1$")
if(native_cockpit)
    set(ORBITER_IMGUI_SOURCE "${ORBITER_ENGINE_BUILD}/_deps/native_imgui-src" CACHE PATH
        "Dear ImGui source used by the matching Orbiter host")
    set(backends "${ORBITER_IMGUI_SOURCE}/backends")
    target_sources(D3D9Client PRIVATE "${backends}/imgui_impl_dx9.cpp" "${backends}/imgui_impl_sdl3.cpp")
    target_include_directories(D3D9Client PRIVATE "${ORBITER_IMGUI_SOURCE}" "${backends}")
    set_source_files_properties("${backends}/imgui_impl_dx9.cpp" PROPERTIES INCLUDE_DIRECTORIES "${DXVK_HEADERS}")
    target_compile_definitions(D3D9Client PRIVATE ORBITER_DXVK_IMGUI)
endif()
set_target_properties(D3D9Client PROPERTIES PREFIX "")
target_compile_features(D3D9Client PRIVATE cxx_std_17)
target_compile_definitions(D3D9Client PRIVATE ORBITER_DXVK_NATIVE ORBITER_PRODUCTION_SHARED
    ORBITER_NATIVE_BUILD_CONFIGURATION="$<CONFIG>")
target_include_directories(D3D9Client PRIVATE "${shared}" "${CMAKE_CURRENT_BINARY_DIR}"
    "../../../Orbitersdk/include" "../../../Src/Orbiter" "${ORBITER_ENGINE_BUILD}/native-sdk")
set_source_files_properties(Device.cpp OrbitalDepth.cpp PROPERTIES INCLUDE_DIRECTORIES "${DXVK_HEADERS}")
target_link_libraries(D3D9Client PRIVATE Freetype::Freetype Fontconfig::Fontconfig SDL3::SDL3 Threads::Threads ${CMAKE_DL_LIBS} "${DXVK_D3D9}"
    "${ORBITER_ENGINE_BUILD}/liborbiter_production_vessels.so"
    "${ORBITER_ENGINE_BUILD}/liborbiter_production_boundary.so")
target_link_options(D3D9Client PRIVATE -Wl,--no-undefined)
install(TARGETS D3D9Client LIBRARY DESTINATION NativeModules/Graphics)

include(CTest)
if(BUILD_TESTING)
    set(tests "${CMAKE_CURRENT_SOURCE_DIR}/../../../Tests/Production/DXVK")
    add_executable(NativeD3D9OrbitalTest OrbitalDepth.cpp "${tests}/OrbitalRender.cpp" "${tests}/CloudPassTest.cpp"
        "${CMAKE_CURRENT_BINARY_DIR}/CommunityShaders.h")
    target_compile_features(NativeD3D9OrbitalTest PRIVATE cxx_std_17)
    target_include_directories(NativeD3D9OrbitalTest PRIVATE . "${DXVK_HEADERS}" "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(NativeD3D9OrbitalTest PRIVATE SDL3::SDL3 "${DXVK_D3D9}")
    add_test(NAME D3D9.OrbitalRender COMMAND NativeD3D9OrbitalTest)

    add_executable(native_terrain_profile_test "${tests}/TerrainProfileTest.cpp")
    target_compile_features(native_terrain_profile_test PRIVATE cxx_std_17)
    target_compile_definitions(native_terrain_profile_test PRIVATE $<TARGET_PROPERTY:D3D9Client,COMPILE_DEFINITIONS>)
    target_include_directories(native_terrain_profile_test PRIVATE . $<TARGET_PROPERTY:D3D9Client,INCLUDE_DIRECTORIES>)
    target_link_libraries(native_terrain_profile_test PRIVATE SDL3::SDL3
        "${ORBITER_ENGINE_BUILD}/liborbiter_production_boundary.so")
    add_test(NAME native_terrain_profile COMMAND native_terrain_profile_test
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../Config/GC/Earth.atm.cfg"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../Config/GC/DG-S.cfg")

    add_executable(native_mesh_mipmap_test "${tests}/MeshMipmapsTest.cpp" MeshMipmaps.cpp Bc1Mip.cpp "${shared}/TextureData.cpp")
    target_compile_features(native_mesh_mipmap_test PRIVATE cxx_std_17)
    target_compile_definitions(native_mesh_mipmap_test PRIVATE $<TARGET_PROPERTY:D3D9Client,COMPILE_DEFINITIONS>)
    target_include_directories(native_mesh_mipmap_test PRIVATE . $<TARGET_PROPERTY:D3D9Client,INCLUDE_DIRECTORIES>)
    target_link_libraries(native_mesh_mipmap_test PRIVATE SDL3::SDL3)
    add_test(NAME native_mesh_mipmaps COMMAND native_mesh_mipmap_test)

    add_executable(native_cloud_test "${tests}/CloudLayerTest.cpp" CloudLayer.cpp "${shared}/TextureData.cpp")
    target_compile_features(native_cloud_test PRIVATE cxx_std_17)
    target_compile_definitions(native_cloud_test PRIVATE $<TARGET_PROPERTY:D3D9Client,COMPILE_DEFINITIONS>)
    target_include_directories(native_cloud_test PRIVATE . $<TARGET_PROPERTY:D3D9Client,INCLUDE_DIRECTORIES>)
    target_link_libraries(native_cloud_test PRIVATE SDL3::SDL3
        "${ORBITER_ENGINE_BUILD}/liborbiter_production_boundary.so")
    add_test(NAME native_cloud_selection COMMAND Python3::Interpreter
        "${tests}/cloud_fixture.py" $<TARGET_FILE:native_cloud_test>)
endif()
