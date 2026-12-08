# 私有 DLL 必须进入隔离 Engine 的首个修订，两个阶段才可复用同一生产图。
function(_pangu_add_windows_game_dependencies)
    set(physics "${engine}/Plugins/Physics")
    file(WRITE "${physics}/Private/Backend.cpp"
        "extern \"C\" __declspec(dllexport) int BackendVersion() { return 1; }\n")
    file(APPEND "${physics}/Private/Physics.cpp"
        "\nextern \"C\" __declspec(dllimport) int BackendVersion();\nconst int kBackendVersion = BackendVersion();\n")
    file(APPEND "${physics}/CMakeLists.txt" [=[
add_library(FixtureGameBackend SHARED Private/Backend.cpp)
target_link_libraries(FixtureEnginePhysics PRIVATE FixtureGameBackend)
]=])

    # 项目自己的共享库经由两个私有链接边消费 modules=[] 插件。
    set(headers "${engine}/Plugins/Headers")
    file(WRITE "${headers}/Leaf.cpp" "extern \"C\" __declspec(dllexport) int Leaf() { return 1; }\n")
    file(WRITE "${headers}/Bridge.cpp" [=[
extern "C" __declspec(dllimport) int Leaf();
extern "C" __declspec(dllexport) int Bridge() { return Leaf(); }
]=])
    file(APPEND "${headers}/CMakeLists.txt" [=[
add_library(FixtureLeaf SHARED Leaf.cpp)
add_library(FixtureBridge SHARED Bridge.cpp)
target_link_libraries(FixtureBridge PRIVATE FixtureLeaf)
]=])
    file(WRITE "${external}/Adapter.cpp" [=[
extern "C" __declspec(dllimport) int Bridge();
extern "C" __declspec(dllexport) int Adapter() { return Bridge(); }
]=])
    file(WRITE "${external}/cmake/PanguProject/Project.cmake" [=[
if(TARGET FixtureGameB_FixtureGameB)
    set(selectedGame FixtureGameB_FixtureGameB)
else()
    set(selectedGame FixtureGameB_FixtureGameRetired)
endif()
add_library(FixtureAdapter SHARED "${PANGU_PROJECT_OWNER_SOURCE}/Adapter.cpp")
target_link_libraries(FixtureAdapter PRIVATE PanguBuildOptions FixtureBridge)
target_link_libraries(${selectedGame} PRIVATE FixtureHeaders FixtureAdapter)
]=])
endfunction()

function(_pangu_build_windows_game project target)
    _pangu_run_project_command(PASS "" ${build} -Project "${project}" -Kind Game -Target "${target}")
endfunction()

function(_pangu_change_windows_game_shader)
    set(fragmentPath "${external}/Shaders/FSL/Graph.frag.fsl")
    file(READ "${fragmentPath}" fragment)
    string(REPLACE "Out = float4(0, 1, 0, 1);" "Out = float4(0.0, 0.0, 1.0, 1.0);" modified "${fragment}")
    if(fragment STREQUAL modified)
        message(FATAL_ERROR "Expected the unchanged project shader: ${fragmentPath}")
    endif()
    file(WRITE "${fragmentPath}" "${modified}")
endfunction()

set(testKind Game)
set(testPreset windows-game-modular)
set(sharedProjectFixtureCustomizer _pangu_add_windows_game_dependencies)
set(sharedProjectFixtureIntegration ON)
include("${projectIntegrationTests}/SharedProjectFixture.cmake")
unset(sharedProjectFixtureCustomizer)

set(origin "${builtIn}")
set(layout "Build/Windows/Game/Modular/Release")
set(originBinary "${origin}/${layout}")
set(shader "CompiledShaders/DIRECT3D12/Graph.frag")
set(host "${binary}/Bin/PanguGame.exe")
set(gameFile "${external}/Source/FixtureGameB/FixtureGameBModule.cpp")
set(package "${projectBinary}/Deploy")
file(APPEND "${external}/Project.toml"
    "\ngame = [{ id = 'fixture.physics', modules = ['FixtureEnginePhysics'] }, { id = 'fixture.headers', modules = [] }]\n")
file(READ "${gameFile}" gameSource)
string(APPEND gameSource [=[

extern "C" __declspec(dllimport) int Adapter();
const int kAdapterVersion = Adapter();
]=])
file(WRITE "${gameFile}" "${gameSource}")

find_program(python NAMES python REQUIRED)
set(gameReuseObserver "${python}" -E -B -X utf8 "${CMAKE_CURRENT_LIST_DIR}/WindowsGameReuse.py")
set(originActions "${PANGU_TEST_ROOT}/EngineAfterFixtureGameA.ninja.log")
set(externalActions "${PANGU_TEST_ROOT}/EngineAfterFixtureGameB.ninja.log")
if(EXISTS "${binary}/.ninja_log")
    message(FATAL_ERROR "The isolated Engine graph must be cold before the first project builds")
endif()
_pangu_build_windows_game("${origin}" FixtureGameADeployGame)
_pangu_run_project_command(PASS "" ${gameReuseObserver} "${originBinary}" "${originActions}")
message(STATUS "${commandStdout}")

_pangu_build_external_direct()
_pangu_run_project_command(PASS "" ${gameReuseObserver} "${originBinary}" "${originActions}" "${projectBinary}"
    --expect-new FixtureEnginePhysics.dll FixtureGameBackend.dll FixtureBridge.dll FixtureLeaf.dll)
message(STATUS "${commandStdout}")
_pangu_run_project_command(PASS "" ${gameReuseObserver} "${projectBinary}" "${externalActions}")
_pangu_run_project_command(PASS "" ${build} -Project "${external}" -Kind Game)
_pangu_require_shared_project_tree()
_pangu_run_project_command(PASS "" ${gameReuseObserver} "${projectBinary}" "${externalActions}" "${projectBinary}")
if(EXISTS "${package}")
    message(FATAL_ERROR "ForGame unexpectedly packaged the external game")
endif()
