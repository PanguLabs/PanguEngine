cmake_minimum_required(VERSION 4.0)

# 仅由本专项的隔离 Producer 通过 CMAKE_PROJECT_PanguEngine_INCLUDE 载入。
if(NOT CMAKE_SCRIPT_MODE_FILE)
    if(NOT PANGU_ENGINE_PRODUCER OR NOT PANGU_TARGET_KIND MATCHES "^(Editor|Game)$"
       OR NOT CMAKE_BINARY_DIR MATCHES "/Tests/SceneGraph[.]EditorAssetFlow/Graph/${PANGU_TARGET_KIND}Engine$")
        message(FATAL_ERROR "Asset observation requires an isolated asset acceptance producer")
    endif()
    function(_pangu_observe_editor_assets)
        if(PANGU_TARGET_KIND STREQUAL Editor)
            target_compile_definitions(PanguSceneEditorFrontend PRIVATE PG_EDITOR_ASSET_OBSERVATION)
            target_include_directories(PanguSceneEditorFrontend PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
        endif()
        target_compile_definitions(PanguRenderer PRIVATE PG_ORIGIN_ASSET_OBSERVATION)
    endfunction()
    cmake_language(DEFER CALL _pangu_observe_editor_assets)
    return()
endif()

set(editorTestName SceneGraph.EditorAssetFlow)
if(CMAKE_HOST_APPLE)
    set(macTestGraph "$ENV{HOME}/PanguEngineBuild/macOS/Tests/Engine")
    execute_process(COMMAND "${CMAKE_COMMAND}" --build "${macTestGraph}" --target PanguEditorAcceptanceObserver
        COMMAND_ERROR_IS_FATAL ANY)
    file(READ "${macTestGraph}/EditorAcceptanceObserver.txt" macObserver)
    include("${CMAKE_CURRENT_LIST_DIR}/SceneProjectFixture.cmake")
    pangu_test_macos_shader_tools(metalTools)
    execute_process(COMMAND "${macObserver}" --preflight RESULT_VARIABLE preflight TIMEOUT 20)
    if(NOT preflight STREQUAL "0" OR NOT metalTools)
        message(FATAL_ERROR "AppKit asset observation pending (observer=${preflight}, metal=${metalTools})")
    endif()
    file(LOCK "$ENV{HOME}/PanguEngineBuild/macOS/Tests/AppKitDesktop.lock" GUARD PROCESS TIMEOUT 30)
endif()
include("${CMAKE_CURRENT_LIST_DIR}/EditorProjectFixture.cmake")
set(PANGU_ENGINE_SOURCE_DIR "${engineSource}")
set(PANGU_TEST_ROOT "${testRoot}")
# 中途退出可能留下绑定旧 Project ID 的部署标记。消费图随当轮受管目录重置，Producer 继续复用。
set(gameGraph "${testRoot}/Game")
file(COPY "${origin}/CMakeLists.txt" "${origin}/Project.toml" "${origin}/AssetStage.json" "${origin}/Assets"
    "${origin}/Shaders" "${origin}/Source" "${origin}/Tests" DESTINATION "${source}")
pangu_test_pin_scene_project("${source}")
if(NOT EXISTS "${source}/AssetStage.json")
    message(FATAL_ERROR "Missing Stage policy in isolated project")
endif()

# NativeProject DDC 和分析数据库都绑定物理项目根。每轮使用未打开过的工程路径。
string(RANDOM LENGTH 12 ALPHABET 0123456789abcdef isolation)
set(recoverySource "${testRoot}/Recovery-${isolation}")
set(recoveryHome "${testRoot}/RecoveryHome")
if(EXISTS "${recoverySource}" OR IS_SYMLINK "${recoverySource}")
    message(FATAL_ERROR "Recovery project already exists")
endif()
file(COPY "${source}/CMakeLists.txt" "${source}/Engine.commit" "${source}/Project.toml"
    "${source}/Assets" "${source}/Shaders" "${source}/Source" "${source}/Tests" "${source}/AssetStage.json"
    DESTINATION "${recoverySource}")
file(MAKE_DIRECTORY "${testRoot}/Home" "${recoveryHome}")
if(CMAKE_HOST_WIN32)
    set(recoveryGraph "${recoverySource}/Build/Windows/Editor/Modular/Release")
else()
    cmake_path(RELATIVE_PATH editorGraph BASE_DIRECTORY "${editorHome}" OUTPUT_VARIABLE relativeEditor)
    set(recoveryGraph "${recoveryHome}/${relativeEditor}")
endif()

# 将独立 Game 的呈现计数绑定本轮 PID 与会话，只改测试副本。
set(module "${source}/Source/OriginGame/OriginGameModule.cpp")
file(READ "${module}" gameplay)
file(COPY_FILE "${CMAKE_CURRENT_LIST_DIR}/EditorAssetGameCapture.h" "${source}/Source/OriginGame/EditorAssetGameCapture.h")
string(REPLACE [=[Observing = HasSignal("observe-scenes");]=] [=[
        Observing = HasSignal("observe-scenes");
        if (Observing)
        {
            pg::test::EditorAssetGameCapture::Start();
        }
]=] observedGame "${gameplay}")
string(REPLACE [=[const bool requestReopen = Observing && HasSignal("reopen");]=] [=[
        if (Observing)
        {
            if (const auto wait = Capture.BeforeFrame(graphics, Requests, Skipped))
            {
                return *wait;
            }
        }
        const bool requestReopen = Observing && HasSignal("reopen");
]=] observedGame "${observedGame}")
string(REPLACE "++Requests;" "++Requests; Capture.Presented(Requests);" observedGame "${observedGame}")
string(REPLACE "unsigned Requests{};" "pg::test::EditorAssetGameCapture Capture; unsigned Requests{};"
       observedGame "${observedGame}")
foreach(hook IN ITEMS EditorAssetGameCapture::Start Capture.BeforeFrame Capture.Presented EditorAssetGameCapture)
    if(NOT observedGame MATCHES "${hook}")
        message(FATAL_ERROR "Missing OriginGame observation entry ${hook}")
    endif()
endforeach()
file(WRITE "${module}" "#include \"EditorAssetGameCapture.h\"\n${observedGame}")
set(platformArgs)
if(CMAKE_TOOLCHAIN_FILE)
    list(APPEND platformArgs "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}")
endif()
function(prepare_asset_editor project graph phase)
    execute_process(COMMAND "${CMAKE_COMMAND}" -S "${project}" -B "${graph}" -G Ninja
        "-DPANGU_ENGINE_SOURCE_DIR=${engineSource}" "-DPANGU_ENGINE_BUILD_ROOT=${producer}"
        "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
        -UPANGU_ASSET_STAGE_REQUEST
        -DCMAKE_BUILD_TYPE=Release ${platformArgs} -DPANGU_TARGET_KIND=Editor -DPANGU_LINK_MODE=Modular
        -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env PANGU_ENGINE_PROJECT_REQUEST=1
        "${CMAKE_COMMAND}" -S "${engineSource}" -B "${producer}"
        "-DCMAKE_PROJECT_PanguEngine_INCLUDE:FILEPATH=${CMAKE_CURRENT_LIST_FILE}"
        COMMAND_ERROR_IS_FATAL ANY)
    build_project("${graph}" OriginGameForEditor ${phase})
    file(READ "${graph}/ProjectRun.json" run)
    string(JSON owner GET "${run}" sourceRoot)
    string(JSON assets GET "${run}" resourceRoot)
    if(NOT owner STREQUAL project OR NOT assets STREQUAL "${project}/Assets")
        message(FATAL_ERROR "Editor graph owner mismatch: ${owner}")
    endif()
endfunction()
prepare_asset_editor("${source}" "${editorGraph}" prepare-editor)
prepare_asset_editor("${recoverySource}" "${recoveryGraph}" prepare-recovery)
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${source}" -B "${gameGraph}" -G Ninja
    "-DPANGU_ENGINE_SOURCE_DIR=${engineSource}" "-DPANGU_ENGINE_BUILD_ROOT=${gameProducer}"
    "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
    -UPANGU_ASSET_STAGE_REQUEST
    -DCMAKE_BUILD_TYPE=Release ${platformArgs} -DPANGU_TARGET_KIND=Game -DPANGU_LINK_MODE=Monolithic
    -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" -E env PANGU_ENGINE_PROJECT_REQUEST=1
    "${CMAKE_COMMAND}" -S "${engineSource}" -B "${gameProducer}"
    "-DCMAKE_PROJECT_PanguEngine_INCLUDE:FILEPATH=${CMAKE_CURRENT_LIST_FILE}"
    COMMAND_ERROR_IS_FATAL ANY)
build_project("${gameGraph}" OriginGameDeployGame prepare-game)
set(editor "${producer}/Bin/PanguEditor${compilerSuffix}")
set(homeArgs)
if(NOT CMAKE_HOST_WIN32)
    list(APPEND homeArgs "${CMAKE_COMMAND}" -E env "HOME=${editorHome}" "CFFIXED_USER_HOME=${editorHome}")
endif()
execute_process(COMMAND ${homeArgs} "${editor}" --project "${source}/Project.toml" --play-scene "/Game/Scenes/origin.scene"
    WORKING_DIRECTORY "${testRoot}" RESULT_VARIABLE status TIMEOUT 180 OUTPUT_VARIABLE output ERROR_VARIABLE errors)
file(WRITE "${testRoot}/play.log" "${output}\n${errors}")
if(NOT status STREQUAL "0" OR NOT output MATCHES "Editor scene play completed")
    message(FATAL_ERROR "Editor --play-scene failed (${status}), see ${testRoot}/play.log")
endif()
if(CMAKE_HOST_WIN32)
    find_program(python NAMES python REQUIRED)
else()
    find_program(python NAMES python3 REQUIRED)
endif()
if(CMAKE_HOST_WIN32)
    file(LOCK "${testBase}/EditorDesktop.lock" GUARD PROCESS TIMEOUT 4800)
endif()
execute_process(COMMAND "${python}" -B "${CMAKE_CURRENT_LIST_DIR}/ObserveEditorAssets.py"
    "${testRoot}" "${editor}" "${gameGraph}" "${PANGU_TEST_BUILD_JOBS}" "${recoverySource}" "${macObserver}"
    RESULT_VARIABLE observed TIMEOUT 4800)
pangu_check_editor_source()
if(NOT observed STREQUAL "0")
    message(FATAL_ERROR "Asset window observation failed (${observed}), see ${testRoot}/Observe")
endif()
execute_process(COMMAND "${python}" -B "${CMAKE_CURRENT_LIST_DIR}/EditorAssetEvidence.py" --check "${testRoot}/Observe"
    COMMAND_ERROR_IS_FATAL ANY)
