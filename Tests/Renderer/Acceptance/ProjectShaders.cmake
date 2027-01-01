cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/RunDesktop.cmake")
set(integration "${PANGU_ENGINE_SOURCE_DIR}/Tests/BuildSystem/Fixtures")
include("${integration}/ProjectTestHelpers.cmake")
_pangu_begin_test_run("${PANGU_TEST_ROOT}")
include("${integration}/SharedHostFixture.cmake")
if(CMAKE_HOST_WIN32)
    set(suffix .exe)
    set(backend DIRECT3D12)
else()
    set(backend VULKAN)
endif()
_pangu_prepare_shared_host_fixture(Game)
set(host "${sharedBinary}/Bin/PanguGame${suffix}")
set(projectHome "${PANGU_TEST_ROOT}/Home")
set(runEnvironment "${CMAKE_COMMAND}" -E env "HOME=${projectHome}")
function(build_project project name)
    if(CMAKE_HOST_WIN32)
        set(platformRoot "${project}/Build/Windows")
    else()
        set(platformRoot "${projectHome}/PanguProjectBuild/${name}/Linux")
    endif()
    _pangu_configure_shared_host_project("${project}" "${name}" "${platformRoot}/Game/Modular/Release")
    set(binary "${projectBinary}")
    _pangu_build_project_fixture("${name}ForGame")
    set(binary "${binary}" PARENT_SCOPE)
endfunction()

function(check_shader_manifest manifest transformed retained)
    file(READ "${manifest}" run)
    string(JSON root GET "${run}" shaderRoot)
    cmake_path(GET manifest PARENT_PATH package)
    cmake_path(ABSOLUTE_PATH root BASE_DIRECTORY "${package}" NORMALIZE)
    string(JSON count LENGTH "${run}" shaders)
    set(expected
        "${backend}/Graph.vert"
        "${backend}/Graph.frag"
    )
    if(CMAKE_HOST_WIN32)
        list(APPEND expected "${backend}/default.rootsig")
    endif()
    if(transformed)
        list(APPEND expected "${backend}/MeshTransform.vert")
    endif()
    if(retained)
        foreach(shader IN ITEMS TVBClear.comp TVBBins.comp TVBFilter.comp TVBRaster.comp
            TVBFullscreen.vert TVBDepth.frag TVBShade.frag)
            list(APPEND expected "${backend}/${shader}")
        endforeach()
        if(CMAKE_HOST_WIN32)
            list(APPEND expected "${backend}/compute.rootsig")
        endif()
    endif()
    list(LENGTH expected wanted)
    if(NOT count EQUAL wanted)
        message(FATAL_ERROR "Expected shader files ${expected}, got ${run}")
    endif()
    math(EXPR last "${count}-1")
    foreach(index RANGE ${last})
        string(
            JSON file
            GET "${run}"
            shaders
            ${index}
        )
        if(NOT file IN_LIST expected OR NOT EXISTS "${root}/${file}")
            message(FATAL_ERROR "Unexpected or missing shader ${root}/${file}")
        endif()
        list(REMOVE_ITEM expected "${file}")
    endforeach()
endfunction()

function(observe project color scenario)
    set(cwd "${PANGU_TEST_ROOT}/Observe/${scenario}")
    _pangu_observe_project_scene("${host}" "${project}" FirstTriangle triangle "${cwd}" "${color}" "${projectHome}")
endfunction()
set(fragment Graph.frag)
foreach(name IN ITEMS X1Game X2Game)
    set(project "${PANGU_TEST_ROOT}/${name}")
    set(module "${project}/Source/${name}")
    file(
        MAKE_DIRECTORY
            "${module}"
            "${project}/Shaders/FSL"
    )
    file(WRITE "${project}/Project.toml" "[project]\nname = '${name}'\n[modules]\ngame = '${name}'\n")
    file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Projects/${name}/Source/${name}/${name}Module.h" DESTINATION "${module}")
    set(label "${name}")
    configure_file("${integration}/GameEntryModule.cpp.in" "${module}/${name}Module.cpp" @ONLY)
    configure_file("${CMAKE_CURRENT_LIST_DIR}/ShaderFixtureGame.h" "${module}/GameEntryFixture.h" COPYONLY)
    file(READ "${PANGU_ENGINE_SOURCE_DIR}/Shaders/FSL/Graph.frag.fsl" sourceFragment)
    if(name STREQUAL X1Game)
        set(color Red)
        set(channels "1, 0, 0, 1")
    else()
        set(color Green)
        set(channels "0, 1, 0, 1")
    endif()
    string(
        REPLACE "Out = In.Color;"
        "Out = float4(${channels});"
        colorFragment
        "${sourceFragment}"
    )
    file(WRITE "${project}/Shaders/FSL/Graph.frag.fsl" "${colorFragment}")
    build_project("${project}" "${name}")
    set(manifest "${binary}/ProjectRun.json")
    set("${name}Manifest" "${manifest}")
    check_shader_manifest("${manifest}" FALSE FALSE)
    file(READ "${manifest}" run)
    string(JSON manifestProject GET "${run}" project)
    string(JSON shaderRoot GET "${run}" shaderRoot)
    if(NOT manifestProject STREQUAL name)
        message(FATAL_ERROR "Expected project ${name} in ${manifest}, found ${manifestProject}")
    endif()
    set("${name}Root" "${shaderRoot}")
    if(name STREQUAL X1Game)
        # 共享宿主旁保留 A 的有效同名字节码，以实际像素区分宿主目录与项目选择。
        file(COPY "${shaderRoot}/" DESTINATION "${sharedBinary}/Bin/CompiledShaders")
    endif()
    observe("${project}" "${color}" "${name}")
endforeach()
set(projectA "${PANGU_TEST_ROOT}/X1Game")
observe("${projectA}" Red X1GameAfterSwitch)
if(NOT EXISTS "${X2GameRoot}/${backend}/${fragment}" OR NOT EXISTS "${X1GameRoot}/${backend}/${fragment}")
    message(FATAL_ERROR "Missing fixture shader for ${backend}")
endif()
set(isolated "${PANGU_TEST_ROOT}/MissingFragment/CompiledShaders")
file(COPY "${X1GameRoot}/" DESTINATION "${isolated}")
file(REMOVE "${isolated}/${backend}/${fragment}")
file(READ "${X1GameManifest}" run)
string(
    JSON run
    SET "${run}"
    shaderRoot
    "\"${isolated}\""
)
file(WRITE "${X1GameManifest}" "${run}\n")
_pangu_run_project_command(
    FAIL
    "Project X1Game: shader unavailable: CompiledShaders/${backend}/${fragment}"
    ${runEnvironment} "${host}"
    --project
    "${projectA}/Project.toml"
    --scene
    triangle
)
# Forge 的路径缓冲区容纳不下根目录时，仍应报告最先请求的具体字节码。
string(REPEAT "a/" 1024 longRoot)
string(
    JSON run
    SET "${run}"
    shaderRoot
    "\"${isolated}/${longRoot}\""
)
file(WRITE "${X1GameManifest}" "${run}\n")
_pangu_run_project_command(
    FAIL
    "Project X1Game: shader unavailable: CompiledShaders/${backend}/Graph.vert"
    ${runEnvironment} "${host}"
    --project
    "${projectA}/Project.toml"
    --scene
    triangle
)
# 使用真实 OriginGame 验证合并后的着色器集合和旧场景的独立绘制路径。
set(origin "${PANGU_TEST_ROOT}/OriginGame")
set(originSource "${PANGU_ENGINE_SOURCE_DIR}/Projects/OriginGame")
file(COPY "${originSource}/Project.toml" "${originSource}/AssetStage.json" "${originSource}/Assets" "${originSource}/Shaders"
    "${originSource}/Source" DESTINATION "${origin}")
build_project("${origin}" OriginGame)
set(compileDatabase "${binary}/compile_commands.json")
set(target OriginGameModule)
set(callbackPath "OriginGame[/\\\\]OriginGameModule[.]cpp$")
include("${CMAKE_CURRENT_LIST_DIR}/CheckGraphicsConsumer.cmake")
# 着色器集合变化时 Stage 可能选择新目录。每次从成功回执定位本轮启动文件。
function(read_origin_stage)
    file(READ "${binary}/Generated/AssetStage/Development/LatestReceipt.json" receipt)
    string(JSON root GET "${receipt}" deploymentRoot)
    set(originManifest "${root}/ProjectRun.json" PARENT_SCOPE)
    set(originHost "${root}/PanguGame${suffix}" PARENT_SCOPE)
    set(publishedShaders "${root}/CompiledShaders" PARENT_SCOPE)
endfunction()
read_origin_stage()
file(READ "${originManifest}" run)
string(JSON manifestProject GET "${run}" project)
if(NOT manifestProject STREQUAL "OriginGame")
    message(FATAL_ERROR "Expected project OriginGame in ${originManifest}, found ${manifestProject}")
endif()
set(originRoot "${binary}/CompiledShaders")
check_shader_manifest("${originManifest}" TRUE TRUE)
set(targets
    MeshTransform
    FirstFrame
    FirstTriangle
    IndexedMesh
    MeshTransform
)
set(scenes
    default
    clear
    triangle
    indexed-mesh
    mesh-transform
)
foreach(target scene IN ZIP_LISTS targets scenes)
    set(cwd "${PANGU_TEST_ROOT}/OriginScenes/${scene}")
    file(MAKE_DIRECTORY "${cwd}")
    file(WRITE "${cwd}/observe-scenes" "")
    _pangu_observe_project_scene("${originHost}" "" "${target}" "${scene}" "${cwd}" "" "${projectHome}")
endforeach()

# 逐步退回旧列表、最小列表和空列表，核对用户文件与其他项目输出。
set(extraShader "${backend}/MeshTransform.vert")
set(fsl "${origin}/Shaders/FSL")
file(REMOVE "${fsl}/retained-scene.list")
_pangu_build_project_fixture(OriginGameForGame)
read_origin_stage()
check_shader_manifest("${originManifest}" TRUE FALSE)
if(EXISTS "${originRoot}/${backend}/TVBClear.comp" OR EXISTS "${originRoot}/${backend}/compute.rootsig")
    message(FATAL_ERROR "Legacy OriginGame selection must retire retained-scene bytecode")
endif()
set(sentinel "${originRoot}/${backend}/user-file")
file(WRITE "${sentinel}" "unmanaged")
file(COPY_FILE "${originRoot}/${extraShader}" "${PANGU_TEST_ROOT}/saved-transform")
file(COPY_FILE "${PANGU_ENGINE_SOURCE_DIR}/Shaders/FSL/Graph.frag.fsl" "${fsl}/Graph.frag.fsl")
file(REMOVE "${fsl}/mesh-transform.list")
_pangu_build_project_fixture(OriginGameForGame)
read_origin_stage()
check_shader_manifest("${originManifest}" FALSE FALSE)
if(EXISTS "${originRoot}/${extraShader}" OR NOT EXISTS "${sentinel}")
    message(FATAL_ERROR "Shrinking OriginGame must retire its transform bytecode and retain user files")
endif()
# 相同路径的用户文件不属于当前清单，即使是有效字节码也不能用于项目绘制。
file(COPY_FILE "${PANGU_TEST_ROOT}/saved-transform" "${originRoot}/${extraShader}")
file(COPY_FILE "${PANGU_TEST_ROOT}/saved-transform" "${publishedShaders}/${extraShader}")
execute_process(
    COMMAND
        ${runEnvironment} "${originHost}" --scene mesh-transform
    WORKING_DIRECTORY "${PANGU_TEST_ROOT}"
    RESULT_VARIABLE rejected
    OUTPUT_VARIABLE output
    ERROR_VARIABLE errors
    TIMEOUT 10
)
if(NOT rejected STREQUAL "1" OR NOT errors MATCHES "OriginGame: shader unavailable: CompiledShaders/${extraShader}")
    message(FATAL_ERROR "Unexpected unlisted shader result ${rejected}: ${errors}")
endif()
file(WRITE "${originRoot}/${backend}/Graph.frag" "user replacement")
file(REMOVE "${fsl}/Graph.frag.fsl")
_pangu_build_project_fixture(OriginGameForGame)
read_origin_stage()
file(READ "${originManifest}" run)
string(JSON count LENGTH "${run}" shaders)
if(
    NOT count
        EQUAL
        0
    OR EXISTS
        "${originRoot}/${backend}/Graph.vert"
    OR (
        CMAKE_HOST_WIN32
        AND EXISTS
            "${originRoot}/${backend}/default.rootsig"
    )
    OR NOT EXISTS
        "${sentinel}"
)
    message(FATAL_ERROR "Empty OriginGame shader selection must retire the remaining owned bytecode")
endif()
file(READ "${originRoot}/${backend}/Graph.frag" contents)
if(NOT contents STREQUAL "user replacement" OR NOT EXISTS "${originRoot}/${extraShader}")
    message(FATAL_ERROR "Shader cleanup changed user-owned files")
endif()
observe("${PANGU_TEST_ROOT}/X2Game" Green X2GameAfterOriginCleanup)
