include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/../Fixtures/IntegrationProjectFixture.cmake")

set(stageProjectName FixtureStage)
set(stageProjectId a7820e5409314f2b92de6f077a2e18c3)
set(stageSceneId 00000000000000000000000000001000)
set(stageGameplayId 00000000000000000000000000003000)
set(stageOverlayId 00000000000000000000000000003001)
set(stageWindowTitle "Stage Fixture")

function(_pangu_check_stage_consumption output products)
    # 只接收同一宿主、同一固定来源从打开到排空的完整快照。
    string(REGEX MATCHALL "stage assets " notifications "${output}")
    list(LENGTH notifications count)
    if(NOT count EQUAL 1 OR NOT output MATCHES "stage assets domain=[1-9][0-9]* batch=[1-9][0-9]* reads=${products} checks=${products} reservations=${products} decodes=${products} handles=${products} drained=1([\r\n]|$)")
        message(FATAL_ERROR "Missing unique Stage manager domain, source or consumption counters: ${output}")
    endif()
endfunction()

function(_pangu_prepare_stage_project project)
    _pangu_prepare_integration_project("${project}" "${stageProjectName}" Stage 0x91 "0, 1, 0, 1")
    if(ARGV1 STREQUAL Empty)
        file(WRITE "${project}/Assets/Readme.txt" "plain resource")
        configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../../Templates/PanguProject/CMakeLists.txt"
            "${project}/CMakeLists.txt" COPYONLY)
        return()
    endif()
    file(READ "${project}/Project.toml" manifest)
    string(REPLACE "[project]\n" "[project]\nid = '${stageProjectId}'\n" manifest "${manifest}")
    file(WRITE "${project}/Project.toml" "${manifest}")
    file(WRITE "${project}/Assets/Scenes/origin.scene"
        "{\"version\":2,\"kind\":\"scene\",\"asset\":\"${stageSceneId}\",\"nodes\":[],\"placements\":[],\"overrides\":[]}")
    file(WRITE "${project}/Assets/Readme.txt" "explicit admission")
    file(WRITE "${project}/Assets/Retired.txt" "retired admission")
    file(WRITE "${project}/Assets/Unknown.txt" "no admission")
    file(WRITE "${project}/Assets/Developer/NotPackaged.txt" "developer only")
    file(WRITE "${project}/Assets/Unselected.gltf"
        [=[{"asset":{"version":"2.0"},"buffers":[{"uri":"Unused.bin","byteLength":4}]}]=])
    file(WRITE "${project}/Assets/Unused.bin" "mesh")
    file(WRITE "${project}/Assets/Unselected.gltf.meta"
        [=[{"version":1,"asset":"00000000000000000000000000004000","importer":"StaticMesh","settings":{}}]=])
    file(WRITE "${project}/Assets/Input/Gameplay.input"
        "{\"version\":2,\"asset\":\"${stageGameplayId}\",\"block\":false,\"bindings\":[{\"action\":\"Stage.Gameplay\",\"type\":\"Digital\",\"behavior\":\"State\",\"device\":\"Keyboard\",\"control\":\"Keyboard.W\",\"consume\":false}]}")
    file(WRITE "${project}/Assets/Input/Overlay.input"
        "{\"version\":2,\"asset\":\"${stageOverlayId}\",\"block\":false,\"bindings\":[{\"action\":\"Stage.Overlay\",\"type\":\"Digital\",\"behavior\":\"State\",\"device\":\"Keyboard\",\"control\":\"Keyboard.E\",\"consume\":false}]}")
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../../Templates/PanguProject/CMakeLists.txt"
        "${project}/CMakeLists.txt" COPYONLY)
    if(CMAKE_HOST_APPLE)
        file(WRITE "${project}/Support/Framework.cpp"
            "extern \"C\" int StageFrameworkValue() noexcept { return 31; }\n")
    endif()
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/StageGame.cpp.in"
        "${project}/Source/${stageProjectName}/${stageProjectName}Module.cpp" @ONLY)
    file(WRITE "${project}/cmake/PanguProject/Project.cmake" [=[
file(APPEND "${CMAKE_BINARY_DIR}/FixtureConfigure.txt" "configured\n")
if(WIN32)
    target_link_libraries(FixtureStage_FixtureStage PRIVATE user32)
elseif(ANDROID)
    target_link_libraries(FixtureStage_FixtureStage PRIVATE log)
elseif(projectAssetStage AND (LINUX OR (APPLE AND NOT IOS)))
    set(host "${arg_ENGINE_ROOT}/Source/Runtime/ProjectHost")
    target_include_directories(FixtureStage_FixtureStage PRIVATE "${host}" "${host}/../Window/Public")
    target_compile_definitions(FixtureStage_FixtureStage PRIVATE PG_STAGE_TEST_REPLAY
        "PG_STAGE_TEST_PROJECT_ID=\"${stageProjectId}\"" "PG_STAGE_TEST_TARGET=\"${stageTarget}\"")
    if(PANGU_LINK_MODE STREQUAL Modular)
        _pangu_attach_stage_startup(FixtureStage_FixtureStage)
        target_sources(FixtureStage_FixtureStage PRIVATE "${host}/GameInputAssets.cpp")
    endif()
    if(APPLE AND NOT IOS)
        add_library(FixtureStageFramework SHARED "${PANGU_PROJECT_OWNER_SOURCE}/Support/Framework.cpp")
        set_target_properties(FixtureStageFramework PROPERTIES FRAMEWORK ON FRAMEWORK_VERSION A
            MACOSX_FRAMEWORK_IDENTIFIER "org.pangu.fixture-stage")
        target_link_libraries(FixtureStage_FixtureStage PRIVATE FixtureStageFramework)
        target_compile_definitions(FixtureStage_FixtureStage PRIVATE PG_STAGE_TEST_FRAMEWORK)
    endif()
endif()
]=])
endfunction()

function(_pangu_write_stage_policy request project)
    cmake_path(GET request PARENT_PATH directory)
    file(RELATIVE_PATH assets "${directory}" "${project}/Assets")
    file(WRITE "${request}" "{
        \"version\":1,
        \"strategy\":\"shipping\",
        \"mounts\":[{\"virtualPrefix\":\"/Game\",\"physicalRoot\":\"${assets}\",\"owner\":\"game\"}],
        \"owners\":[{\"domain\":\"Project\",\"id\":\"game\",\"declarationKey\":\"/Project.toml\"}],
        \"initialMappings\":[{\"id\":\"${stageGameplayId}\",\"priority\":10}],
        \"cook\":{\"roots\":[\"${stageSceneId}\"]},
        \"cache\":{\"mode\":\"readWrite\"},
        \"exportedTags\":[],
        \"raw\":[{\"key\":\"/Game/Readme.txt\",\"ruleLocation\":\"/raw/0\"},
                 {\"key\":\"/Game/Retired.txt\",\"ruleLocation\":\"/raw/1\"}],
        \"window\":{\"title\":\"${stageWindowTitle}\",\"width\":640,\"height\":480,\"mode\":\"Windowed\",\"resizable\":true}
    }\n")
endfunction()

function(_pangu_stage_products output root)
    file(READ "${root}/Current.json" entry)
    string(JSON compiled GET "${entry}" root)
    string(JSON count LENGTH "${entry}" catalogs)
    math(EXPR last "${count} - 1")
    set(products "[]")
    foreach(index RANGE ${last})
        string(JSON path GET "${entry}" catalogs ${index} path)
        file(READ "${root}/${compiled}/${path}" catalog)
        string(JSON rows GET "${catalog}" products)
        string(JSON products SET "${products}" ${index} "${rows}")
    endforeach()
    if(NOT products MATCHES "${stageSceneId}" OR NOT products MATCHES "${stageGameplayId}")
        message(FATAL_ERROR "Missing Stage scene or input products: ${products}")
    endif()
    set("${output}" "${products}" PARENT_SCOPE)
endfunction()
