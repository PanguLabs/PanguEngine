cmake_minimum_required(VERSION 4.0)

# TEST_LAUNCHER 仅在用例自己的工作目录内制备部署。发现阶段直接透传。
math(EXPR last "${CMAKE_ARGC} - 1")
set(consumer)
foreach(index RANGE 6 ${last})
    list(APPEND consumer "${CMAKE_ARGV${index}}")
endforeach()
if("--gtest_list_tests" IN_LIST consumer)
    execute_process(COMMAND ${consumer} COMMAND_ERROR_IS_FATAL ANY)
    return()
endif()

if(NOT CMAKE_CURRENT_BINARY_DIR MATCHES "/Tests/PanguAssetHostTests[.]")
    message(FATAL_ERROR "须在 CTest 用例目录执行")
endif()
set(origin "${engine}/Projects/OriginGame")
set(manifest "${origin}/Project.toml")
set(gameplay "${origin}/Assets/Input/Gameplay.input.json")
find_package(Git REQUIRED QUIET)
function(snapshot out)
    file(SHA256 "${manifest}" projectDigest)
    file(SHA256 "${gameplay}" inputDigest)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${engine}" --no-optional-locks status --porcelain
        --ignore-submodules=all -- Projects/OriginGame
        OUTPUT_VARIABLE status COMMAND_ERROR_IS_FATAL ANY)
    set(${out} "${projectDigest};${inputDigest};${status}" PARENT_SCOPE)
endfunction()

snapshot(before)
file(READ "${manifest}" project)
file(READ "${gameplay}" mapping)
string(REGEX MATCH [=[inputMappings *= *\[\{id *= *"([0-9a-f]+)", *path *= *"Input/Gameplay.input.json"]=] registration "${project}")
set(id "${CMAKE_MATCH_1}")
string(REGEX MATCH [=[initialMappings *= *\[\{id *= *"([0-9a-f]+)", *priority *= *(-?[0-9]+)]=] active "${project}")
set(priority "${CMAKE_MATCH_2}")
if(NOT id STREQUAL "00000000000000000000000000003000" OR NOT id STREQUAL CMAKE_MATCH_1 OR NOT priority STREQUAL "0")
    message(FATAL_ERROR "OriginGame 输入登记发生变化")
endif()
string(JSON version GET "${mapping}" version)
string(JSON count LENGTH "${mapping}" bindings)
if(NOT version EQUAL 1 OR NOT count EQUAL 3)
    message(FATAL_ERROR "OriginGame v1 映射或绑定数量发生变化")
endif()
foreach(control IN ITEMS Keyboard.E Gamepad.FaceSouth Touch.Primary)
    string(FIND "${mapping}" "\"${control}\"" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "缺少原始绑定 ${control}")
    endif()
endforeach()

set(projectId a7820e5409314f2b92de6f077a2e18c3)
set(sceneId 00000000000000000000000000001000)
file(REMOVE_RECURSE Producer Published)
file(MAKE_DIRECTORY Producer/Game/Assets/Input Producer/Game/Assets/Scenes Producer/Engine)
file(WRITE Producer/Game/Project.toml "[project]\nname = 'OriginInput'\nid = '${projectId}'\n")
string(JSON mapping SET "${mapping}" version 2)
string(JSON mapping SET "${mapping}" asset "\"${id}\"")
file(WRITE Producer/Game/Assets/Input/Gameplay.input "${mapping}")
file(WRITE Producer/Game/Assets/Scenes/origin.scene
    "{\"version\":2,\"kind\":\"scene\",\"asset\":\"${sceneId}\",\"nodes\":[],\"placements\":[],\"overrides\":[]}")
set(template [=[{
  "version":1, "engineRoot":"Engine", "projectRoot":"Game", "buildRoot":"Build", "destination":"Delivery",
  "target":"Windows", "projectId":"@projectId@",
  "targetId":{"platform":"Windows","architecture":"AMD64","configuration":"Debug"},
  "layout":"bundle", "strategy":"shipping", "workRoot":"Build/Stage",
  "mounts":[{"virtualPrefix":"/Game","physicalRoot":"Game/Assets","owner":"game"}],
  "owners":[{"domain":"Project","id":"game"}], "initialMappings":[{"id":"@id@","priority":@priority@}],
  "cook":{"roots":["@sceneId@"]}, "cache":{"mode":"readWrite"}, "tools":{},
  "exportedTags":[], "raw":[], "supportFiles":[],
  "window":{"title":"Origin Input","width":640,"height":480,"mode":"Windowed","resizable":true}
}]=])
string(CONFIGURE "${template}" request @ONLY)
if(CMAKE_CURRENT_BINARY_DIR MATCHES "[.]AssetHost[.]Forge(Dds|Ktx)$")
    set(encoding "${CMAKE_MATCH_1}")
    if(encoding STREQUAL Ktx)
        string(JSON request SET "${request}" target "\"Android\"")
        string(JSON request SET "${request}" targetId platform "\"Android\"")
        string(JSON request SET "${request}" targetId architecture "\"arm64-v8a\"")
    endif()
    if(CMAKE_HOST_WIN32)
        set(suffix .exe)
    endif()
    string(JSON request SET "${request}" tools assetTool "\"${forge}/PanguRenderAssetTool${suffix}\"")
    string(JSON request SET "${request}" tools converter "\"${forge}/ForgeAssetPipelineCmd${suffix}\"")
    string(JSON request SET "${request}" tools patch "\"${engine}/Source/ThirdParty/TheForge/Patch/0004-asset-pipeline-deterministic-geometry.patch\"")
    set(assets Producer/Game/Assets)
    file(COPY "${origin}/Assets/Meshes/wall.gltf" "${origin}/Assets/Meshes/wall-data.bin" DESTINATION "${assets}/Meshes")
    file(COPY "${origin}/Assets/Textures/brick.png" DESTINATION "${assets}/Textures")
    file(WRITE "${assets}/Meshes/wall.gltf.meta"
        [=[{"version":1,"asset":"00000000000000000000000000004000","importer":"StaticMesh","settings":{}}]=])
    file(WRITE "${assets}/Textures/brick.png.meta"
        [=[{"version":1,"asset":"00000000000000000000000000005000","importer":"BaseColorTexture","settings":{}}]=])
    file(WRITE "${assets}/Materials/brick.material"
        [=[{"version":1,"asset":"00000000000000000000000000006000","baseColorTexture":"00000000000000000000000000005000"}]=])
    string(JSON request SET "${request}" cook roots
        [=[["00000000000000000000000000004000","00000000000000000000000000006000"]]=])
endif()
file(WRITE Producer/request.json "${request}")
execute_process(COMMAND "${tool}" stage-assets --request "${CMAKE_CURRENT_BINARY_DIR}/Producer/request.json"
    --batch a7820e5409314f2b92de6f077a2e18c4 WORKING_DIRECTORY Producer
    OUTPUT_VARIABLE receipt COMMAND_ERROR_IS_FATAL ANY)
string(JSON descriptor GET "${receipt}" manifestPath)
file(READ "${descriptor}" deployment)
string(JSON payload GET "${deployment}" payload)
file(RENAME "${payload}" Published)
file(REMOVE_RECURSE Producer)
execute_process(COMMAND ${consumer} RESULT_VARIABLE result)
snapshot(after)
if(NOT before STREQUAL after)
    message(FATAL_ERROR "OriginGame 输入摘要或 git 状态发生变化")
endif()
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "Stage 消费进程失败 ${result}")
endif()
