include("${projectFixtures}/SharedHostFixture.cmake")

_pangu_prepare_engine_producer()
file(COPY "${projectFixtures}/FixtureEnginePlugins/" DESTINATION "${producer}/Plugins")
set(physics "${producer}/Plugins/Physics")
file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Tests/Meta/Fixtures/MetaActor.h" DESTINATION "${physics}/Public")
file(APPEND "${physics}/CMakeLists.txt" [=[
if(BROKEN_LINK)
    target_link_libraries(FixtureEnginePhysics PRIVATE MissingSdk::Library)
endif()
if(NOT DEFINED META_VISIBILITY)
    set(META_VISIBILITY public)
endif()
pangu_meta_headers(TARGET FixtureEnginePhysics ROOT "${CMAKE_CURRENT_SOURCE_DIR}/Public"
    VISIBILITY "${META_VISIBILITY}" EMIT check HEADERS MetaActor.h)
]=])
foreach(id IN ITEMS helper missing top)
    file(MAKE_DIRECTORY "${producer}/Plugins/${id}")
    file(WRITE "${producer}/Plugins/${id}/Plugin.toml" "[plugin]\nid='fixture.${id}'\n")
endforeach()
file(WRITE "${producer}/Plugins/helper/CMakeLists.txt" [=[
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Reject")
    message(FATAL_ERROR "Rejected standalone helper")
endif()
add_library(FixtureHelper STATIC Helper.cpp)
]=])
file(WRITE "${producer}/Plugins/helper/Helper.cpp" "int FixtureHelperValue() { return 1; }\n")
file(WRITE "${producer}/Plugins/top/CMakeLists.txt" [=[
add_library(FixtureTop INTERFACE)
target_link_libraries(FixtureTop INTERFACE "$<BUILD_INTERFACE:FixtureHelper>")
]=])
file(WRITE "${producer}/Plugins/missing/CMakeLists.txt" "find_package(PanguMissingFixtureSDK REQUIRED)\n")
set(request [=[{"owner":"FixtureEnginePhysics","header":"Public/MetaActor.h","emit":"typed_access"}]=])
set(argA "-DPANGU_ENGINE_PLUGINS=fixture.physics")
set(metaRoot "${producerBuild}/Generated/PanguMeta/Release/FixtureEnginePhysics")
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguEnginePublication.cmake")
# 使用正式消费入口提交 Physics 请求，再直接从同一生产根构建 Engine 自选的 Helper。
list(APPEND configureProducer -DPANGU_ENGINE_PRODUCER=ON)
_pangu_run_project_command(PASS "" ${configureProducer} -DPANGU_ENABLED_PLUGINS=fixture.helper)
file(MAKE_DIRECTORY "${producer}/Projects")
_pangu_commit_fixture_engine("${producer}" revision)
file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Projects/OriginGame" DESTINATION "${PANGU_TEST_ROOT}" PATTERN Build EXCLUDE)
set(project "${PANGU_TEST_ROOT}/OriginGame")
file(WRITE "${project}/Engine.commit" "${revision}\n")
file(APPEND "${project}/Project.toml" "\n[plugins]\neditor=[{id='fixture.physics',modules=['FixtureEnginePhysics']}]\n")
set(projectBuild "${PANGU_TEST_ROOT}/ProjectBuild")
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -G Ninja -S "${producer}/cmake/ProjectConsumer" -B "${projectBuild}"
    ${projectCompilerArgs} -DCMAKE_BUILD_TYPE=Release -DPANGU_LINK_MODE=Modular -DPANGU_TARGET_KIND=Editor
    "-DPANGU_PROJECT_MANIFEST=${project}/Project.toml" "-DPANGU_ENGINE_SOURCE_DIR=${producer}"
    "-DPANGU_ENGINE_BUILD_ROOT=${producerBuild}")
set(buildProject "${CMAKE_COMMAND}" --build "${projectBuild}" --target build.ninja)
set(buildHelper "${CMAKE_COMMAND}" --build "${producerBuild}" --target FixtureHelper)
_pangu_run_project_command(PASS "" ${buildProject})
_pangu_run_project_command(PASS "" ${buildHelper})
pangu_engine_export_view("${producerBuild}" view)
include("${view}/Request.cmake")
load_cache("${producerBuild}" READ_WITH_PREFIX direct_ PANGU_ENGINE_PLUGINS PANGU_ENGINE_MODULES PANGU_ENGINE_META_REQUESTS)
if(NOT engineRequestedPlugins STREQUAL "fixture.helper" OR engineRequestedModules OR
    DEFINED direct_PANGU_ENGINE_PLUGINS OR DEFINED direct_PANGU_ENGINE_MODULES OR DEFINED direct_PANGU_ENGINE_META_REQUESTS)
    message(FATAL_ERROR "Standalone build kept the Project plugin, module or Meta request")
endif()
_pangu_engine_reply_index("${producerBuild}" firstIndex)
_pangu_run_project_command(PASS "no work to do" ${buildHelper})
_pangu_engine_reply_index("${producerBuild}" nextIndex)
if(NOT firstIndex STREQUAL nextIndex)
    message(FATAL_ERROR "Repeated standalone build reconfigured the producer")
endif()
_pangu_run_project_command(PASS "" ${buildProject})
pangu_engine_export_view("${producerBuild}" view)
include("${view}/Request.cmake")
if(NOT engineRequestedPlugins STREQUAL "fixture.physics" OR NOT engineRequestedModules STREQUAL "fixture.physics/FixtureEnginePhysics")
    message(FATAL_ERROR "Project build did not restore its requested Physics module")
endif()
file(TOUCH "${producer}/Plugins/helper/Reject")
_pangu_run_project_command(FAIL "Rejected standalone helper" ${buildHelper})
file(REMOVE "${producer}/Plugins/helper/Reject")
_pangu_run_project_command(PASS "FixtureHelper" "${CMAKE_COMMAND}" --build "${producerBuild}" --target help)
_pangu_reject_test_text("${commandOutput}" "FixtureEnginePhysics:")
# 独立图已就绪时，纯 help 仍只查询目标，不执行待处理的 CMake 输入。
file(TOUCH "${producer}/Plugins/helper/Reject" "${producer}/Plugins/helper/CMakeLists.txt")
_pangu_run_project_command(PASS "FixtureHelper" "${CMAKE_COMMAND}" --build "${producerBuild}" --target help)
file(REMOVE "${producer}/Plugins/helper/Reject")

_pangu_run_project_command(PASS "" ${configureProducer} "${argA}" "-DPANGU_ENGINE_META_REQUESTS=[${request}]")
set(buildPhysics "${CMAKE_COMMAND}" -E env PANGU_ENGINE_PROJECT_REQUEST=1 "${CMAKE_COMMAND}" --build "${producerBuild}" --target FixtureEnginePhysics)
_pangu_run_project_command(PASS "" ${buildPhysics})
set(header "${metaRoot}/Public/MetaActor.gen.h")
file(SHA256 "${header}" firstHeader)
pangu_engine_export_view("${producerBuild}" view)
set(relativePlugin "Plugins/fixture.physics/Targets.cmake")
set(pluginExport "${view}/${relativePlugin}")
file(SHA256 "${pluginExport}" firstExport)
string(REPLACE typed_access description descriptionRequest "${request}")
_pangu_run_project_command(FAIL "MissingSdk::Library" ${configureProducer} "-DPANGU_ENGINE_PLUGINS=fixture.physics;fixture.helper"
    -DBROKEN_LINK=ON "-DPANGU_ENGINE_META_REQUESTS=[${descriptionRequest}]")
pangu_engine_export_view("${producerBuild}" view)
file(SHA256 "${view}/${relativePlugin}" preservedExport)
include("${view}/Request.cmake")
if(NOT firstExport STREQUAL preservedExport OR NOT engineRequestedPlugins STREQUAL "fixture.physics")
    message(FATAL_ERROR "Generate failure damaged the previous plugin interface")
endif()
_pangu_run_project_command(PASS "" ${configureProducer} --fresh "${argA}" -DBROKEN_LINK=OFF "-DPANGU_ENGINE_META_REQUESTS=[]")
file(READ "${metaRoot}/Meta.request.json" recovered)
string(JSON hasTyped GET "${recovered}" headers 0 typed_access)
string(JSON hasDescription GET "${recovered}" headers 0 description)
if(NOT hasTyped OR hasDescription)
    message(FATAL_ERROR "Generate failure committed a rejected Meta capability")
endif()
_pangu_run_project_command(PASS "" ${configureProducer} "-DPANGU_ENGINE_PLUGINS=fixture.top;fixture.helper" "-DPANGU_ENGINE_META_REQUESTS=[]")
set(consumer "${PANGU_TEST_ROOT}/Import")
file(MAKE_DIRECTORY "${consumer}")
file(WRITE "${consumer}/MetaUse.cpp" [=[
#include <MetaActor.gen.h>

static_assert(pg::meta::TypeTraits<pg::test::meta_fixture::Actor>::HasTypedAccess);
static_assert(pg::meta::TypeTraits<pg::test::meta_fixture::Actor>::HasDescription);
]=])
file(WRITE "${consumer}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 4.0)
project(EnginePluginImport LANGUAGES C CXX)
include("${PANGU_ENGINE_BUILD_ROOT}/Generated/Engine/Config.cmake")
pangu_import_engine_plugins("${REQUESTED}")
if(REQUESTED STREQUAL "fixture.top" AND (NOT TARGET FixtureTop OR NOT TARGET FixtureHelper))
    message(FATAL_ERROR "Missing transitive helper library")
endif()
if(REQUESTED STREQUAL "fixture.physics")
    add_library(MetaUse OBJECT MetaUse.cpp)
    target_link_libraries(MetaUse PRIVATE PanguBuildOptions FixtureEnginePhysics PanguMetaUsage_FixtureEnginePhysics)
endif()
]=])
set(import "${CMAKE_COMMAND}" -G Ninja -S "${consumer}" -B "${consumer}/Build" ${projectCompilerArgs}
    -DCMAKE_BUILD_TYPE=Release -DPANGU_TARGET_KIND=Editor -DPANGU_LINK_MODE=Modular
    "-DPANGU_ENGINE_BUILD_ROOT=${producerBuild}" "-DPANGU_ENGINE_SOURCE_DIR=${producer}")
_pangu_run_project_command(PASS "" ${import} -DREQUESTED=fixture.top)
_pangu_run_project_command(FAIL "outside the current producer request" ${import} -DREQUESTED=fixture.physics)
set(published "${producerBuild}/Generated/Engine/Published")
file(SHA256 "${published}/${relativePlugin}" secondExport)
file(SHA256 "${header}" secondHeader)
if(NOT firstHeader STREQUAL secondHeader OR NOT firstExport STREQUAL secondExport)
    message(FATAL_ERROR "An unrelated plugin request changed Physics exports")
endif()
string(REPLACE MetaActor.h Missing.h missingRequest "${request}")
set(ownerState "${published}/Meta/FixtureEnginePhysics.json")
pangu_engine_export_view("${producerBuild}" view)
set(requestFile "${view}/Request.cmake")
file(SHA256 "${ownerState}" previousState)
file(SHA256 "${requestFile}" previousRequest)
_pangu_run_project_command(FAIL "unregistered_input" ${configureProducer} "${argA}"
    "-DPANGU_ENGINE_META_REQUESTS=[${descriptionRequest},${missingRequest}]")
file(SHA256 "${published}/${relativePlugin}" failedExport)
file(SHA256 "${ownerState}" failedState)
pangu_engine_export_view("${producerBuild}" view)
file(SHA256 "${view}/Request.cmake" failedRequest)
if(NOT firstExport STREQUAL failedExport OR NOT previousState STREQUAL failedState OR NOT previousRequest STREQUAL failedRequest)
    message(FATAL_ERROR "A rejected Meta request replaced the published Physics capability, request or targets")
endif()
_pangu_run_project_command(PASS "" ${configureProducer} "${argA}" "-DPANGU_ENGINE_META_REQUESTS=[${descriptionRequest}]")
_pangu_run_project_command(PASS "" ${buildPhysics})
_pangu_run_project_command(PASS "" ${import} -DREQUESTED=fixture.physics)
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" --build "${consumer}/Build" --target MetaUse)
file(READ "${metaRoot}/Meta.request.json" mergedRequest)
foreach(capability IN ITEMS typed_access description)
    string(JSON enabled GET "${mergedRequest}" headers 0 ${capability})
    if(NOT enabled)
        message(FATAL_ERROR "Missing previously requested ${capability} for Physics")
    endif()
endforeach()
_pangu_run_project_command(FAIL "Unknown requested Engine plugin module" ${configureProducer}
    "-DPANGU_ENGINE_MODULES=fixture.physics/Unknown")
_pangu_run_project_command(FAIL "unregistered_input" ${configureProducer}
    "-DPANGU_ENGINE_MODULES=fixture.physics/FixtureEnginePhysics" -DMETA_VISIBILITY=private)
_pangu_run_project_command(PASS "" ${configureProducer} "-DPANGU_ENGINE_META_REQUESTS=[]")
_pangu_run_project_command(PASS "" ${configureProducer} -DMETA_VISIBILITY=public)
file(READ "${metaRoot}/Meta.request.json" refreshed)
foreach(capability IN ITEMS typed_access description)
    string(JSON enabled GET "${refreshed}" headers 0 ${capability})
    if(enabled)
        message(FATAL_ERROR "Private header capability survived re-registration: ${capability}")
    endif()
endforeach()

# 同一生产根先接收项目请求，再独立启用另一插件，最后恢复项目请求。
_pangu_run_project_command(PASS "" ${configureProducer} "${argA}"
    "-DPANGU_ENGINE_MODULES=fixture.physics/FixtureEnginePhysics" "-DPANGU_ENGINE_META_REQUESTS=[${request}]")
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -S "${producer}" -B "${producerBuild}"
    -DPANGU_ENABLED_PLUGINS=fixture.helper)
pangu_engine_export_view("${producerBuild}" view)
include("${view}/Request.cmake")
if(NOT engineRequestedPlugins STREQUAL "fixture.helper")
    message(FATAL_ERROR "Standalone Engine did not honor its plugin selection: ${engineRequestedPlugins}")
endif()
_pangu_run_project_command(PASS "" ${configureProducer} "${argA}")
pangu_engine_export_view("${producerBuild}" view)
include("${view}/Request.cmake")
if(NOT engineRequestedPlugins STREQUAL "fixture.physics")
    message(FATAL_ERROR "Engine did not restore the Project plugin request: ${engineRequestedPlugins}")
endif()
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -S "${producer}" -B "${producerBuild}" "-DPANGU_ENABLED_PLUGINS=")
pangu_engine_export_view("${producerBuild}" view)
include("${view}/Request.cmake")
if(NOT engineRequestedPlugins STREQUAL "")
    message(FATAL_ERROR "Standalone Engine kept a Project plugin after clearing its selection: ${engineRequestedPlugins}")
endif()

# 选择夹具独立使用宿主缓存，保留同一用例内的跨模式复用。
set(PANGU_META_HOST_BUILD_ROOT "${PANGU_TEST_ROOT}/Tests/Selection")
list(FILTER behaviorToolArgs EXCLUDE REGEX "^-DPANGU_META_HOST_BUILD_ROOT=")
list(APPEND behaviorToolArgs "-DPANGU_META_HOST_BUILD_ROOT=${PANGU_META_HOST_BUILD_ROOT}")
# 缺失启用接线、未启用 CMakeLists 被执行或 ALL 泄漏均须失败。
foreach(linkMode IN ITEMS Monolithic Modular)
    set(selection "Selection-${linkMode}")
    _pangu_configure_behavior_fixture(
        "${selection}"
        "fixture.physics;mygame.gameplay"
        PASS
        ""
        "-DPANGU_LINK_MODE=${linkMode}"
    )
    file(READ "${binary}/PluginVisits.txt" visits)
    file(STRINGS "${producer}/PluginVisits.txt" engineVisits)
    list(REMOVE_DUPLICATES engineVisits)
    if(NOT visits STREQUAL "mygame.gameplay\n" OR NOT engineVisits STREQUAL "fixture.physics")
        message(FATAL_ERROR "Only enabled plugins should execute, in ID order: ${visits}")
    endif()
    file(READ "${binary}/compile_commands.json" commands)
    _pangu_require_test_text("${commands}" "Gameplay.cpp")
    file(READ "${producer}/compile_commands.json" engineCommands)
    _pangu_require_test_text("${engineCommands}" "Physics.cpp")
    _pangu_reject_test_text("${commands}" "EditorExtras.cpp")
    _pangu_build_project_fixture(MyGameProbe)
    file(
        GLOB libraries
        "${producer}/Lib/*Physics*"
        "${producer}/Bin/*Physics*"
        "${binary}/Lib/*Gameplay*"
        "${binary}/Bin/*Physics*"
        "${binary}/Bin/*Gameplay*"
    )
    if(libraries)
        message(FATAL_ERROR "The independent Probe built unconsumed enabled plugins: ${libraries}")
    endif()
    file(APPEND "${source}/Plugins/EditorExtras/Private/EditorExtras.cpp" "\n// 未启用插件的增量输入\n")
    _pangu_build_project_fixture(MyGameProbe)
    _pangu_require_test_text("${commandOutput}" "no work to do")

    _pangu_configure_behavior_fixture(
        "${selection}"
        "fixture.physics;mygame.gameplay;mygame.editor-extras"
        PASS
        ""
        "-DPANGU_FIXTURE_PROBE_DEPENDENCIES:STRING=MyGameGameplay"
        "-DPANGU_LINK_MODE=${linkMode}"
    )
    _pangu_build_project_fixture(MyGameProbe)
    file(
        GLOB physics
        "${producer}/Lib/*Physics*"
        "${producer}/Bin/*Physics*"
    )
    file(
        GLOB gameplay
        "${binary}/Lib/*Gameplay*"
        "${binary}/Bin/*Gameplay*"
    )
    file(
        GLOB editor
        "${binary}/Lib/*EditorExtras*"
        "${binary}/Bin/*EditorExtras*"
    )
    if(NOT physics OR NOT gameplay OR editor)
        message(FATAL_ERROR "Probe must build only its transitive plugin libraries")
    endif()
    _pangu_run_project_command(
        PASS
        ""
        ninja
        -C
        "${binary}"
        -t
        commands
        MyGameProbe
    )
    _pangu_require_test_text("${commandOutput}" "Gameplay.cpp")
    file(READ "${producer}/.ninja_log" engineActions)
    _pangu_require_test_text("${engineActions}" "Physics.cpp")
    _pangu_reject_test_text("${commandOutput}" "EditorExtras.cpp")
    _pangu_run_project_command(
        PASS
        ""
        ninja
        -C
        "${binary}"
        -t
        targets
        all
    )
    _pangu_require_test_text("${commandOutput}" "MyGameEditorExtras")
    _pangu_build_project_fixture(MyGameEditorExtras)
    file(
        GLOB editor
        "${binary}/Lib/*EditorExtras*"
        "${binary}/Bin/*EditorExtras*"
    )
    if(NOT editor)
        message(FATAL_ERROR "Explicit plugin target did not build")
    endif()
endforeach()

_pangu_configure_behavior_fixture(Selection "missing.plugin" FAIL "missing.plugin")
_pangu_configure_behavior_fixture(Selection "fixture.physics;fixture.physics" FAIL "Duplicate")
_pangu_configure_behavior_fixture(Selection "Fixture.Physics" FAIL "requires a plugin id and a modules array")
_pangu_configure_behavior_fixture(Selection "mygame.gameplay" FAIL "FixtureEnginePhysics")
file(
    APPEND "${source}/Plugins/EditorExtras/CMakeLists.txt"
    "\nadd_library(FixtureEnginePhysics STATIC Private/EditorExtras.cpp)\n"
)
_pangu_configure_behavior_fixture(Selection "fixture.physics;mygame.editor-extras" FAIL "FixtureEnginePhysics")
message(STATUS "Plugin selection, late target dependencies and consumer-only builds passed")
