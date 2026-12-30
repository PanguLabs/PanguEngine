include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/../Fixtures/IntegrationProjectFixture.cmake")
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguBuildTool.cmake")

# Copy 与 Migration 必须是同级普通目录。独立请求验证通过后才会写入副本和切换回执。
function(_pangu_prepare_origin_copy project buildRoot request)
    if(NOT project STREQUAL "${buildRoot}/Copy" OR EXISTS "${project}" OR EXISTS "${buildRoot}/Migration")
        message(FATAL_ERROR "Expected a fresh isolated migration workspace: ${buildRoot}")
    endif()
    set(original "${PANGU_ENGINE_SOURCE_DIR}/Projects/OriginGame")
    foreach(item IN ITEMS Assets Source Shaders Tests CMakeLists.txt Project.toml)
        file(COPY "${original}/${item}" DESTINATION "${project}")
    endforeach()
    if(NOT originPlatform)
        set(originPlatform "${CMAKE_HOST_SYSTEM_NAME}")
        if(CMAKE_HOST_APPLE)
            set(originPlatform macOS)
        endif()
    endif()
    if(NOT originArchitecture)
        set(originArchitecture x64)
        if(CMAKE_HOST_APPLE OR originPlatform MATCHES "^(Android|iOS)$")
            set(originArchitecture arm64)
        endif()
    endif()
    if(NOT originToolGraph)
        set(originToolGraph "${buildRoot}/Tools")
    endif()
    pangu_prepare_build_tool(tool "${originToolGraph}" ForgeAssetPipelineCmd)
    get_property(assetTool GLOBAL PROPERTY PANGU_RENDER_ASSET_TOOL_EXECUTABLE)
    get_property(converter GLOBAL PROPERTY PANGU_FORGE_ASSET_PIPELINE_EXECUTABLE)
    set(patch "${PANGU_ENGINE_SOURCE_DIR}/Source/ThirdParty/TheForge/Patch/0004-asset-pipeline-deterministic-geometry.patch")
    _pangu_run_project_command(PASS "" "${tool}" migrate-assets export
        --project "${project}/Project.toml" --build-root "${buildRoot}")
    set(plan "${buildRoot}/Migration/plan.json")
    file(READ "${plan}" document)
    string(JSON id GET "${document}" ids Project.toml)
    string(JSON right GET "${document}" ids Meshes/right-panel.gltf)
    set(stage "${buildRoot}/Migration/Staged")
    set(validation "${buildRoot}/Migration/Validation/request.json")
    file(WRITE "${validation}" "{
        \"version\":1,\"strategy\":\"shipping\",\"layout\":\"bundle\",
        \"engineRoot\":\"${PANGU_ENGINE_SOURCE_DIR}\",\"projectRoot\":\"${stage}\",\"projectId\":\"${id}\",
        \"mounts\":[{\"virtualPrefix\":\"/Game\",\"physicalRoot\":\"${stage}/Assets\",\"owner\":\"game\"}],
        \"owners\":[{\"domain\":\"Project\",\"id\":\"game\",\"declarationKey\":\"/Project.toml\"}],
        \"initialMappings\":[{\"id\":\"00000000000000000000000000003000\",\"priority\":0}],
        \"sceneSchema\":\"/Game/Scenes/origin.schema.json\",
        \"cook\":{\"roots\":[\"${right}\",\"00000000000000000000000000001000\"]},
        \"cache\":{\"mode\":\"readWrite\"},\"exportedTags\":[],\"raw\":[],
        \"window\":{\"title\":\"OriginGame\",\"width\":640,\"height\":480,\"mode\":\"Windowed\",\"resizable\":true},
        \"target\":\"${originPlatform}\",
        \"targetId\":{\"platform\":\"${originPlatform}\",\"architecture\":\"${originArchitecture}\",\"configuration\":\"Release\"},
        \"tools\":{\"assetTool\":\"${assetTool}\",\"converter\":\"${converter}\",\"patch\":\"${patch}\"},
        \"supportFiles\":[],\"buildRoot\":\"Build\",\"workRoot\":\"Build/Stage\",\"destination\":\"Delivery\"}")
    _pangu_run_project_command(PASS "" "${tool}" migrate-assets apply
        --plan "${plan}" --copy-root "${project}" --request "${validation}")
    file(READ "${project}/Build/StageReceipt.json" receipt)
    string(JSON batch GET "${receipt}" batch)
    string(JSON manifest GET "${receipt}" manifestPath)
    string(JSON expected GET "${receipt}" manifestHash)
    file(SHA256 "${manifest}" actual)
    if(NOT actual STREQUAL expected OR NOT manifest STREQUAL "${buildRoot}/Migration/Validation/Build/Stage/Batches/${batch}/deployment.json")
        message(FATAL_ERROR "Migration returned a stale bundle: ${receipt}")
    endif()
    cmake_path(GET manifest PARENT_PATH directory)
    file(READ "${directory}/Payload/current.json" bundle)
    string(JSON bundleProject GET "${bundle}" projectId)
    if(NOT bundleProject STREQUAL id)
        message(FATAL_ERROR "Wrong project in the independently validated bundle")
    endif()
    file(COPY_FILE "${directory}/Payload/current.json" "${buildRoot}/BundleEntry.json")
    file(READ "${project}/AssetStage.json" policy)
    if(NOT request STREQUAL "${project}/AssetStage.json")
        string(JSON policy SET "${policy}" mounts 0 physicalRoot "\"${project}/Assets\"")
        file(WRITE "${request}" "${policy}")
    endif()
    _pangu_read_fixture_engine_head(head)
    file(WRITE "${project}/Engine.commit" "${head}\n")
    set(originProjectId "${id}" PARENT_SCOPE)
endfunction()
