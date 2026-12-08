cmake_minimum_required(VERSION 4.0)
if(NOT DEFINED PANGU_OWNERSHIP_STAGE)
    set(PANGU_OWNERSHIP_STAGE All)
endif()
if(NOT PANGU_OWNERSHIP_STAGE MATCHES "^(All|Base|Project|Engine|Provider)$")
    message(FATAL_ERROR "Ownership requires stage All, Base, Project, Engine or Provider")
endif()
include("${projectFixtures}/ProjectTestHelpers.cmake")
_pangu_begin_test_run("${PANGU_TEST_ROOT}")
include("${PANGU_ENGINE_SOURCE_DIR}/Tests/BuildSystem/Fixtures/BehaviorFixture.cmake")
_pangu_prepare_behavior_fixture()
set(ownershipFixture "${CMAKE_CURRENT_LIST_DIR}/Fixtures/TestOwnership")

function(_pangu_check_plugin_test_ownership engineExpected projectExpected collaborationExpected probeExpected)
    _pangu_run_project_command(
        PASS
        ""
        "${CMAKE_CTEST_COMMAND}"
        --test-dir
        "${binary}"
        --show-only=json-v1
    )
    set(json "${commandStdout}")
    foreach(
        entry
        IN
        ITEMS
            "FixtureEnginePhysicsPluginTests.PhysicsPlugin.DefinitionMatchesModule|${engineExpected}|engine|fixture.physics|unit"
            "TestOwnershipPluginCase.OwnershipProbe.Passes|${projectExpected}|project|mygame.gameplay|unit"
            "TestOwnershipProjectCase.OwnershipProbe.Passes|${collaborationExpected}|project||integration"
            "TestOwnershipProjectProbe|${probeExpected}|project||integration"
    )
        string(
            REPLACE "|"
            ";"
            fields
            "${entry}"
        )
        list(GET fields 0 wanted)
        list(GET fields 1 expected)
        list(GET fields 2 owner)
        list(GET fields 3 plugin)
        list(GET fields 4 boundary)
        if(NOT expected)
            string(
                REGEX REPLACE "[.].*$"
                ""
                disabledTarget
                "${wanted}"
            )
            _pangu_reject_test_text("${json}" "${disabledTarget}")
        endif()
        set(found OFF)
        string(JSON count LENGTH "${json}" tests)
        if(count GREATER 0)
            math(EXPR last "${count} - 1")
            foreach(index RANGE 0 ${last})
                string(
                    JSON name
                    GET "${json}"
                    tests
                    ${index}
                    name
                )
                if(NOT name STREQUAL wanted)
                    continue()
                endif()
                set(found ON)
                string(
                    JSON properties
                    GET "${json}"
                    tests
                    ${index}
                    properties
                )
                _pangu_require_test_text("${properties}" "owner.${owner}")
                _pangu_require_test_text("${properties}" "boundary.${boundary}")
                _pangu_require_test_text("${properties}" "area.build")
                _pangu_require_test_text("${properties}" "run.full")
                if(plugin)
                    _pangu_require_test_text("${properties}" "plugin.${plugin}")
                else()
                    _pangu_reject_test_text("${properties}" "plugin.")
                endif()
                if(NOT wanted STREQUAL "TestOwnershipProjectProbe")
                    _pangu_require_test_text("${properties}" "run.fast")
                else()
                    _pangu_require_test_text("${properties}" "run.precommit")
                    _pangu_reject_test_text("${properties}" "run.fast")
                endif()
            endforeach()
        endif()
        if(expected AND NOT found)
            message(FATAL_ERROR "Missing owned test ${wanted}: ${json}")
        elseif(NOT expected AND found)
            message(FATAL_ERROR "Disabled owner/Plugin registered ${wanted}")
        endif()
    endforeach()
endfunction()

if(PANGU_OWNERSHIP_STAGE STREQUAL "All" OR PANGU_OWNERSHIP_STAGE STREQUAL "Base")
    # 工具的来源字段是接线契约；无效值不能退回到路径或调用方猜测。
    set(originSource "${PANGU_TEST_ROOT}/OriginValidation")
    file(MAKE_DIRECTORY "${originSource}")
    file(
        WRITE "${originSource}/CMakeLists.txt"
        [=[
    cmake_minimum_required(VERSION 4.0)
    project(OriginValidation LANGUAGES NONE)
    include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguPlugins.cmake")
    function(pangu_prepare_build_tool output)
        set(${output} origin-fixture-tool PARENT_SCOPE)
    endfunction()
    function(execute_process)
        cmake_parse_arguments(arg "" "RESULT_VARIABLE;OUTPUT_VARIABLE;ERROR_VARIABLE" "COMMAND" ${ARGN})
        set(json "{\"plugins\":[{\"id\":\"fixture.physics\",\"name\":\"\",\"version\":\"\",\"source_dir\":\"unused\",\"manifest_path\":\"unused\"")
        if(NOT PANGU_MOCK_ORIGIN STREQUAL "missing")
            string(APPEND json ",\"origin\":\"${PANGU_MOCK_ORIGIN}\"")
        endif()
        string(APPEND json "}]}")
        set(${arg_RESULT_VARIABLE} 0 PARENT_SCOPE)
        set(${arg_OUTPUT_VARIABLE} "${json}" PARENT_SCOPE)
        set(${arg_ERROR_VARIABLE} "" PARENT_SCOPE)
    endfunction()
    pangu_discover_plugins(ENGINE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}" OUTPUT_JSON json)
    ]=]
    )
    foreach(origin IN ITEMS missing plugin)
        _pangu_run_project_command(
            FAIL
            ".origin"
            "${CMAKE_COMMAND}"
            -S
            "${originSource}"
            -B
            "${PANGU_TEST_ROOT}/Origin-${origin}"
            -G
            Ninja
            "-DPANGU_ENGINE_SOURCE_DIR=${PANGU_ENGINE_SOURCE_DIR}"
            "-DPANGU_MOCK_ORIGIN=${origin}"
        )
    endforeach()
endif()

# 保留 Base 的插件来源负例，项目与 Engine 在各自产物根验证。
function(_pangu_configure_behavior_ownership name tests mode)
    set(project "${behaviorEngine}/Projects/${name}")
    file(COPY "${behaviorFixture}/" DESTINATION "${project}")
    file(COPY "${ownershipFixture}" DESTINATION "${project}/Tests")
    file(APPEND "${project}/cmake/PanguProject/Project.cmake"
        [=[include("${fixtureSource}/Tests/TestOwnership/Project.cmake")
]=])
    file(APPEND "${project}/Plugins/Gameplay/Tests/CMakeLists.txt"
        [=[include("${PANGU_PROJECT_OWNER_SOURCE}/Tests/TestOwnership/Plugin.cmake")
]=])
    set(requests)
    foreach(id IN LISTS ARGN)
        if(id STREQUAL "fixture.physics")
            set(modules "['FixtureEnginePhysics']")
        else()
            set(modules "[]")
        endif()
        list(APPEND requests "{id='${id}', modules=${modules}}")
    endforeach()
    list(JOIN requests ", " requests)
    file(WRITE "${project}/Project.toml" "[project]\nname='ProjectBehavior'\n[modules]\ngame='FixtureGame'\n"
        "[plugins]\ngame=[${requests}]\n")
    set(variant "${PANGU_TEST_ROOT}/${name}")
    if(CMAKE_HOST_WIN32)
        set(projectPlatformRoot "${project}/Build/Windows")
    elseif(CMAKE_HOST_APPLE)
        set(projectPlatformRoot "${variant}/Home/PanguProjectBuild/ProjectBehavior/macOS")
    else()
        set(projectPlatformRoot "${variant}/Home/PanguProjectBuild/ProjectBehavior/Linux")
    endif()
    set(binary "${projectPlatformRoot}/Tests/Project")
    _pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -S "${project}" -B "${binary}" -G Ninja
        ${projectCompilerArgs} ${behaviorToolArgs} "-DPANGU_ENGINE_SOURCE_DIR=${behaviorEngine}"
        "-DPANGU_ENGINE_BUILD_ROOT=${variant}/Engine" -DCMAKE_BUILD_TYPE=Release
        "-DBUILD_TESTING=${tests}" -DPANGU_TARGET_KIND=Game "-DPANGU_LINK_MODE=${mode}")
    set(binary "${binary}" PARENT_SCOPE)
    set(producer "${variant}/Engine" PARENT_SCOPE)
endfunction()

function(_pangu_build_engine_ownership)
    set(binary "${PANGU_TEST_ROOT}/EngineTests/Tests/Engine")
    _pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -S "${behaviorEngine}" -B "${binary}" -G Ninja
        ${projectCompilerArgs} ${behaviorToolArgs} -DCMAKE_BUILD_TYPE=Release
        -DPANGU_LINK_MODE=Modular -DPANGU_TARGET_KIND=Game -DPANGU_ENGINE_PRODUCER=ON
        -DBUILD_TESTING=ON -DPANGU_BUILD_ENGINE_TESTS=ON
        -DPANGU_ENABLED_PLUGINS=fixture.physics)
    _pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" --build "${binary}" --parallel 1 --target PanguTestsFast)
    _pangu_check_plugin_test_ownership(ON OFF OFF OFF)
    _pangu_run_project_command(PASS "" "${CMAKE_CTEST_COMMAND}" --test-dir "${binary}"
        --no-tests=error -R "^FixtureEnginePhysicsPluginTests[.]" --output-on-failure)
endfunction()

if(PANGU_OWNERSHIP_STAGE STREQUAL "All" OR PANGU_OWNERSHIP_STAGE STREQUAL "Base")
    _pangu_configure_behavior_ownership(NoPlugins ON Modular)
    _pangu_build_project_fixture(TestOwnershipProjectProbe)
    _pangu_check_plugin_test_ownership(OFF OFF OFF ON)
    _pangu_run_project_command(PASS "" "${CMAKE_CTEST_COMMAND}" --test-dir "${binary}"
        --no-tests=error -R "^TestOwnershipProjectProbe$" --output-on-failure)
    _pangu_configure_behavior_ownership(AllDisabled OFF Modular fixture.physics mygame.gameplay)
    _pangu_check_plugin_test_ownership(OFF OFF OFF OFF)
    _pangu_run_project_command(PASS "" "${CMAKE_CTEST_COMMAND}" --test-dir "${binary}" --show-only=json-v1)
    string(JSON count LENGTH "${commandStdout}" tests)
    if(NOT count EQUAL 0)
        message(FATAL_ERROR "BUILD_TESTING=OFF must register no Project correctness tests")
    endif()
endif()

if(PANGU_OWNERSHIP_STAGE STREQUAL "All" OR PANGU_OWNERSHIP_STAGE STREQUAL "Project")
    _pangu_configure_behavior_ownership(ProjectOnly ON Monolithic fixture.physics mygame.gameplay)
    _pangu_build_project_fixture(MyGameProbe)
    foreach(input IN ITEMS Physics.cpp Gameplay.cpp TestOwnershipPluginCase TestOwnershipProjectCase)
        _pangu_reject_test_text("${commandOutput}" "${input}")
    endforeach()
    foreach(tier IN ITEMS Fast Precommit Full)
        _pangu_build_project_fixture("PanguTests${tier}")
        if(tier STREQUAL "Fast")
            foreach(input IN ITEMS Physics.cpp Gameplay.cpp TestOwnershipPluginCase TestOwnershipProjectCase)
                _pangu_require_test_text("${commandOutput}" "${input}")
            endforeach()
        endif()
    endforeach()
    _pangu_check_plugin_test_ownership(OFF ON ON ON)
    _pangu_run_project_command(PASS "" ninja -C "${binary}" -t commands TestOwnershipProjectCase)
    _pangu_reject_test_text("${commandOutput}" "EngineHost.cpp")
    _pangu_run_project_command(PASS "" "${CMAKE_CTEST_COMMAND}" --test-dir "${binary}"
        --no-tests=error --output-on-failure)
    _pangu_build_project_fixture(MyGameProbe)
    _pangu_reject_test_text("${commandOutput}" "Building CXX object")
endif()

if(PANGU_OWNERSHIP_STAGE STREQUAL "All" OR PANGU_OWNERSHIP_STAGE STREQUAL "Engine")
    _pangu_build_engine_ownership()
endif()

if(PANGU_OWNERSHIP_STAGE STREQUAL "All" OR PANGU_OWNERSHIP_STAGE STREQUAL "Provider")
    _pangu_configure_behavior_ownership(ProviderOnly ON Modular fixture.physics)
    _pangu_build_project_fixture(PanguTestsPrecommit)
    _pangu_check_plugin_test_ownership(OFF OFF OFF ON)
    file(GLOB unconsumedPhysics "${producer}/Lib/*Physics*" "${producer}/Bin/*Physics*")
    if(unconsumedPhysics)
        message(FATAL_ERROR "An unrelated project host built the enabled Physics runtime")
    endif()
    _pangu_run_project_command(PASS "" "${CMAKE_CTEST_COMMAND}" --test-dir "${binary}"
        --no-tests=error -R "^TestOwnershipProjectProbe$" --output-on-failure)
    include("${CMAKE_CURRENT_LIST_DIR}/CheckIndependentPhysicsConsumer.cmake")
endif()
