set(editorGraph "${source}/Build/Windows/Editor/Modular/Release")
set(editorProducer "${testRoot}/EditorProducer")
set(editorHost "${editorProducer}/Bin/PanguEditor.exe")
set(projectManifest "${source}/Project.toml")
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${source}" -B "${editorGraph}" -G Ninja
    "-DPANGU_ENGINE_SOURCE_DIR=${engineSource}" "-DPANGU_ENGINE_BUILD_ROOT=${editorProducer}"
    "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
    -DCMAKE_BUILD_TYPE=Release ${platformArgs} -DPANGU_TARGET_KIND=Editor -DPANGU_LINK_MODE=Modular
    "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${editorGraph}" --parallel "${PANGU_TEST_BUILD_JOBS}"
    --target OriginGameForEditor COMMAND_ERROR_IS_FATAL ANY)

# 普通激活不创建 World，裸相对清单路径也可运行完整场景。
execute_process(COMMAND "${editorHost}" --project Project.toml WORKING_DIRECTORY "${source}"
    TIMEOUT 30 RESULT_VARIABLE activatedStatus OUTPUT_VARIABLE activatedOut ERROR_VARIABLE activatedError)
if(NOT activatedStatus STREQUAL "0" OR NOT activatedOut MATCHES "Docking Game fixture activated" OR
        activatedOut MATCHES "Docking project control installed")
    message(FATAL_ERROR "Editor activation failed (${activatedStatus}): ${activatedOut}\n${activatedError}")
endif()
execute_process(COMMAND "${editorHost}" --project Project.toml --play-scene "${sceneKey}"
    WORKING_DIRECTORY "${source}" TIMEOUT 30 RESULT_VARIABLE relativeStatus
    OUTPUT_VARIABLE relativeOut ERROR_VARIABLE relativeError)
if(NOT relativeStatus STREQUAL "0" OR NOT relativeOut MATCHES "Editor scene play completed" OR
        relativeOut MATCHES "Docking World retirement busy")
    message(FATAL_ERROR "Relative project scene failed (${relativeStatus}): ${relativeOut}\n${relativeError}")
endif()

# 控制每个 World 的停止回调连续返回两次 Busy。
file(TOUCH "${editor}/BusyStop")
execute_process(COMMAND "${editorHost}" --project "${projectManifest}" --play-scene "${sceneKey}"
    WORKING_DIRECTORY "${editor}" TIMEOUT 30 RESULT_VARIABLE editorStatus
    OUTPUT_VARIABLE editorOut ERROR_VARIABLE editorError)
string(REGEX MATCHALL "Docking project control installed" installs "${editorOut}")
list(LENGTH installs installCount)
string(REGEX MATCHALL "Docking World retirement busy" waits "${editorOut}")
list(LENGTH waits waitCount)
if(NOT editorStatus STREQUAL "0" OR NOT installCount EQUAL 2 OR NOT waitCount EQUAL 4 OR
        NOT editorOut MATCHES "Editor scene play completed")
    message(FATAL_ERROR "Editor did not prepare and drain both Worlds (${editorStatus}): ${editorOut}\n${editorError}")
endif()
message(STATUS "Docking Editor installed the project component in both Worlds and drained ${waitCount} Busy polls")

# 资源一直 Busy，直到 EngineHost 开始 Shutdown 并关闭 Host admission。
set(persistentStop "${editor}/PersistentStop")
file(MAKE_DIRECTORY "${persistentStop}")
file(TOUCH "${persistentStop}/BusyUntilHostShutdown")
execute_process(COMMAND "${editorHost}" --project "${projectManifest}" --play-scene "${sceneKey}"
    WORKING_DIRECTORY "${persistentStop}" TIMEOUT 5 RESULT_VARIABLE persistentStatus
    OUTPUT_VARIABLE persistentOut ERROR_VARIABLE persistentError)
if(NOT persistentStatus STREQUAL "1" OR NOT persistentError MATCHES "Editor scene cleanup failed: domain=.* code=15" OR
        NOT persistentOut MATCHES "Docking Host finished World retirement")
    message(FATAL_ERROR "Editor did not hand persistent Busy back to the Host (${persistentStatus}): ${persistentOut}\n${persistentError}")
endif()
message(STATUS "Docking Editor returned Busy within its budget and Host finished retirement")

# 根字段指向独立场景，独立场景的锚点又指回根，形成两条启动依赖边。
set(cycleRoot "00000000000000000000000000000900")
set(cycleChild "00000000000000000000000000000910")
set(cyclePlacement "00000000000000000000000000000920")
set(cycleNode "00000000000000000000000000000101")
set(childNode "00000000000000000000000000000911")
set(cycleKey "Scenes/cycle.scene.json")
set(childKey "Scenes/cycle-child.scene.json")
string(JSON root SET "${dock}" asset "\"${cycleRoot}\"")
string(JSON root REMOVE "${root}" nodes 0 components 2)
set(branch [=[{"id":"@cyclePlacement@","asset":"@cycleChild@","kind":"scene","parent":"@cycleNode@"}]=])
string(CONFIGURE "${branch}" branch @ONLY)
string(JSON root SET "${root}" placements "[${branch}]")
string(JSON root SET "${root}" overrides "[]")
set(target [=[{"top":"@cyclePlacement@","object":{"node":"@childNode@","placements":[]}}]=])
string(CONFIGURE "${target}" target @ONLY)
string(JSON root SET "${root}" nodes 0 components 1 fields 1 value reference target "${target}")
string(JSON spatial GET "${dock}" nodes 0 components 0)
file(WRITE "${source}/Assets/${cycleKey}" "${root}")
file(WRITE "${source}/Assets/${childKey}"
    "{\"version\":1,\"kind\":\"scene\",\"asset\":\"${cycleChild}\",\"placements\":[],\"overrides\":[],"
    "\"nodes\":[{\"id\":\"${childNode}\",\"name\":\"Child\",\"parent\":null,\"components\":[${spatial}]}]}")
file(READ "${projectManifest}" currentManifest)
string(REPLACE "scenes = [" "scenes = [{id='${cycleRoot}',path='${cycleKey}'}, {id='${cycleChild}',path='${childKey}'}, "
    cycleManifest "${currentManifest}")
file(WRITE "${projectManifest}" "${cycleManifest}")
execute_process(COMMAND "${editorHost}" --project "${projectManifest}" --play-scene "${cycleKey}"
    WORKING_DIRECTORY "${editor}" TIMEOUT 30 RESULT_VARIABLE cycleStatus
    OUTPUT_VARIABLE cycleOut ERROR_VARIABLE cycleError)
execute_process(COMMAND "${editorGraph}/BuildTools/PanguBuildTool/PanguBuildTool.exe" scene-cook
    --project "${projectManifest}" --scene "${cycleKey}" --output "${editor}/cycle.recipe"
    --depfile "${editor}/cycle.recipe.d" RESULT_VARIABLE cookStatus ERROR_VARIABLE cookError)
file(WRITE "${projectManifest}" "${currentManifest}")
string(REGEX MATCH "StartupCycle[^\r\n]*[\r\n]+  instance=[^\r\n]*[\r\n]+  instance=[^\r\n]*" cookIssue "${cookError}")
if(NOT cycleStatus STREQUAL "1" OR cookStatus STREQUAL "0" OR NOT cookIssue MATCHES "source=[0-9a-f]+" OR
        NOT cookIssue MATCHES "targetObject=" OR NOT cookIssue MATCHES "anchor")
    message(FATAL_ERROR "Expected an anchor and field startup cycle: ${cycleOut}\n${cycleError}\n${cookError}")
endif()
string(FIND "${cycleError}" "${cookIssue}" sameIssue)
if(sameIssue LESS 0)
    message(FATAL_ERROR "Editor and Cook diagnostics differ:\n${cycleError}\n${cookError}")
endif()
message(STATUS "Docking Editor and Cook emitted the same startup cycle identity and both edges")
