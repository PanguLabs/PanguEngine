cmake_minimum_required(VERSION 4.0)
set(testKind Game)
set(testPreset windows-game-modular)
include("${CMAKE_CURRENT_LIST_DIR}/SharedProjectFixture.cmake")

# 让选中的引擎插件真实使用一个仅私有链接的 DLL，覆盖构建树导入丢失私有边的情况。
set(physics "${engine}/Plugins/Physics")
file(WRITE "${physics}/Private/Backend.cpp" "extern \"C\" __declspec(dllexport) int BackendVersion() { return 1; }\n")
file(
    APPEND "${physics}/Private/Physics.cpp"
    "\nextern \"C\" __declspec(dllimport) int BackendVersion();\nconst int kBackendVersion = BackendVersion();\n"
)
file(
    APPEND "${physics}/CMakeLists.txt"
    "\nadd_library(FixtureGameBackend SHARED Private/Backend.cpp)\ntarget_link_libraries(FixtureEnginePhysics PRIVATE FixtureGameBackend)\n"
)
# 另一条依赖链从项目自己的共享库穿过私有边，进入 modules=[] 的插件。
set(headers "${engine}/Plugins/Headers")
file(WRITE "${headers}/Leaf.cpp" "extern \"C\" __declspec(dllexport) int Leaf() { return 1; }\n")
file(
    WRITE "${headers}/Bridge.cpp"
    "extern \"C\" __declspec(dllimport) int Leaf();\nextern \"C\" __declspec(dllexport) int Bridge() { return Leaf(); }\n"
)
file(
    APPEND "${headers}/CMakeLists.txt"
    [=[
add_library(FixtureLeaf SHARED Leaf.cpp)
add_library(FixtureBridge SHARED Bridge.cpp)
target_link_libraries(FixtureBridge PRIVATE FixtureLeaf)
]=]
)
file(
    WRITE "${external}/Adapter.cpp"
    "extern \"C\" __declspec(dllimport) int Bridge();\nextern \"C\" __declspec(dllexport) int Adapter() { return Bridge(); }\n"
)
file(
    APPEND "${external}/cmake/PanguProject/Project.cmake"
    [=[
add_library(FixtureAdapter SHARED "${PANGU_PROJECT_OWNER_SOURCE}/Adapter.cpp")
target_link_libraries(FixtureAdapter PRIVATE PanguBuildOptions FixtureBridge)
target_link_libraries(X1Game_X1Game PRIVATE FixtureAdapter)
]=]
)
execute_process(
    COMMAND
        git -C "${engine}" add -- Plugins
    COMMAND_ERROR_IS_FATAL ANY
)
_pangu_pin_fixture_revision()

file(
    APPEND "${external}/Project.toml"
    "\ngame = [{ id = 'fixture.physics', modules = ['FixtureEnginePhysics'] }, { id = 'fixture.headers', modules = [] }]\n"
)
set(origin "${engine}/Projects/OriginGame")
file(READ "${origin}/Source/OriginGame/OriginGameModule.cpp" gameSource)
string(
    REPLACE "OriginGame"
    "X1Game"
    gameSource
    "${gameSource}"
)
set(gameFile "${external}/Source/X1Game/X1GameModule.cpp")
string(
    APPEND gameSource
    "\nextern \"C\" __declspec(dllimport) int Adapter();\nconst int kAdapterVersion = Adapter();\n"
)
file(WRITE "${gameFile}" "${gameSource}")
file(COPY "${origin}/Shaders" DESTINATION "${external}")
file(COPY "${engine}/Shaders/FSL/Graph.frag.fsl" DESTINATION "${external}/Shaders/FSL")
set(host "${binary}/Bin/PanguGame.exe")
_pangu_build_external_direct()
set(layout "Build/Windows/Game/Modular/Release")
set(shader "CompiledShaders/DIRECT3D12/Graph.frag")

function(_pangu_build_game project name)
    _pangu_run_project_command(
        PASS
        ""
        ${build}
        -Project
        "${project}"
        -Kind
        Game
        -Target
        "${name}DeployGame"
    )
endfunction()
_pangu_build_game("${origin}" OriginGame)
set(monitored
    "${host}"
    "${binary}/Bin/PanguRenderer.dll"
    "${origin}/${layout}/Bin/PanguGame-OriginGame.dll"
    "${origin}/${layout}/${shader}"
)
function(_pangu_game_stamps output)
    set(stamps)
    foreach(file IN LISTS monitored)
        file(
            TIMESTAMP "${file}"
            stamp
            "%s%f"
        )
        if(NOT stamp)
            message(FATAL_ERROR "Missing native artifact: ${file}")
        endif()
        list(APPEND stamps "${stamp}")
    endforeach()
    set(${output} "${stamps}" PARENT_SCOPE)
endfunction()
_pangu_game_stamps(before)
_pangu_run_project_command(
    PASS
    ""
    ${build}
    -Project
    "${external}"
    -Kind
    Game
)
_pangu_require_shared_project_tree()
if(EXISTS "${external}/${layout}/Deploy")
    message(FATAL_ERROR "ForGame unexpectedly packaged the external game")
endif()
set(devCwd "${PANGU_TEST_ROOT}/RunDevelopment")
file(MAKE_DIRECTORY "${devCwd}")
file(WRITE "${devCwd}/observe-scenes" "")
_pangu_run_project_command(
    PASS
    "Normal exit 0"
    powershell.exe
    -NoProfile
    -NonInteractive
    -ExecutionPolicy
    Bypass
    -File
    "${PANGU_SOURCE_ROOT}/Tests/Renderer/Acceptance/ObserveWin32.ps1"
    -Project
    "${external}/Project.toml"
    -Executable
    "${host}"
    -WorkingDirectory
    "${devCwd}"
    -LinkMode
    Modular
    -Target
    FirstTriangle
    -Scene
    triangle
)
_pangu_build_game("${external}" X1Game)
set(package "${external}/${layout}/Deploy")
file(READ "${package}/Project.run.json" manifest)
_pangu_reject_test_text("${manifest}" "${PANGU_TEST_ROOT}")
_pangu_reject_test_text("${manifest}" "X1Inspector")
foreach(
    file
    IN
    ITEMS
        PanguGame-X1Game.dll
        FixtureEnginePhysics.dll
        FixtureGameBackend.dll
        FixtureBridge.dll
        FixtureLeaf.dll
        FixtureAdapter.dll
        PanguRenderer.dll
        PanguApplication.dll
        D3D12/D3D12Core.dll
        "${shader}"
)
    if(NOT EXISTS "${package}/${file}")
        message(FATAL_ERROR "Missing packaged dependency: ${file}")
    endif()
endforeach()
if(EXISTS "${package}/X1Inspector.dll" OR EXISTS "${package}/PanguGame-OriginGame.dll")
    message(FATAL_ERROR "Package contains another project or editor module")
endif()

# C++ 和 Shader 分别修改，既要看到本项目的内容变化，也要核对另一侧没有被重建。
file(
    TIMESTAMP "${external}/${layout}/${shader}"
    shaderStamp
    "%s%f"
)
string(
    REPLACE "DisplayName = \"X1Game\""
    "DisplayName = \"GameChanged\""
    gameSource
    "${gameSource}"
)
file(WRITE "${gameFile}" "${gameSource}")
file(SHA256 "${package}/PanguGame-X1Game.dll" oldDll)
_pangu_build_game("${external}" X1Game)
file(SHA256 "${package}/PanguGame-X1Game.dll" newDll)
file(
    TIMESTAMP "${external}/${layout}/${shader}"
    afterSource
    "%s%f"
)
if(oldDll STREQUAL newDll OR NOT afterSource STREQUAL shaderStamp)
    message(FATAL_ERROR "Game source change did not isolate module recompilation")
endif()
set(projectDll "${external}/${layout}/Bin/PanguGame-X1Game.dll")
file(
    TIMESTAMP "${projectDll}"
    dllStamp
    "%s%f"
)
file(SHA256 "${package}/${shader}" oldShader)
file(READ "${external}/Shaders/FSL/Graph.frag.fsl" fragment)
string(
    REPLACE "Out = In.Color;"
    "Out = float4(0.0, 1.0, 0.0, 1.0);"
    fragment
    "${fragment}"
)
file(WRITE "${external}/Shaders/FSL/Graph.frag.fsl" "${fragment}")
_pangu_build_game("${external}" X1Game)
file(SHA256 "${package}/${shader}" newShader)
file(
    TIMESTAMP "${projectDll}"
    afterShader
    "%s%f"
)
_pangu_game_stamps(after)
if(oldShader STREQUAL newShader OR NOT afterShader STREQUAL dllStamp OR NOT after STREQUAL before)
    message(FATAL_ERROR "Unexpected shared Game or shader rebuild")
endif()

file(RENAME "${package}" "${PANGU_TEST_ROOT}/ExternalPackage")
file(RENAME "${origin}/${layout}/Deploy" "${PANGU_TEST_ROOT}/NativePackage")
file(RENAME "${external}" "${PANGU_TEST_ROOT}/HiddenProject")
file(RENAME "${engine}" "${PANGU_TEST_ROOT}/HiddenEngine")
foreach(name IN ITEMS Native External)
    set(cwd "${PANGU_TEST_ROOT}/Run${name}")
    file(MAKE_DIRECTORY "${cwd}")
    file(WRITE "${cwd}/observe-scenes" "")
    set(color)
    if(name STREQUAL External)
        set(color
            -ShaderColor
            Green
        )
    endif()
    _pangu_run_project_command(
        PASS
        ""
        powershell.exe
        -NoProfile
        -NonInteractive
        -ExecutionPolicy
        Bypass
        -File
        "${PANGU_SOURCE_ROOT}/Tests/Renderer/Acceptance/ObserveWin32.ps1"
        -Executable
        "${PANGU_TEST_ROOT}/${name}Package/PanguGame.exe"
        -WorkingDirectory
        "${cwd}"
        -LinkMode
        Modular
        -Target
        FirstTriangle
        -Scene
        triangle
        -VerifyPackage
        ${color}
    )
endforeach()
