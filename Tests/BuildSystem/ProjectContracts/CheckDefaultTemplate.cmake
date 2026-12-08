# 夹具保留正式默认目录规则，且不写入日常 Engine 生产图。
set(sharedSource "${PANGU_TEST_ROOT}/TemplateEngine")
set(PANGU_META_HOST_BUILD_ROOT "${PANGU_TEST_ROOT}/Tests")
_pangu_prepare_native_engine_fixture("${PANGU_ENGINE_SOURCE_DIR}" "${sharedSource}" toolArgs Shaders)
_pangu_commit_fixture_engine("${sharedSource}" sharedRevision)
set(configureTemplate "${CMAKE_COMMAND}")
if(CMAKE_HOST_WIN32)
    set(suffix .exe)
else()
    set(templateHome "${PANGU_TEST_ROOT}/TemplateHome")
    file(MAKE_DIRECTORY "${templateHome}")
    set(configureTemplate "${CMAKE_COMMAND}" -E env "HOME=${templateHome}" "${CMAKE_COMMAND}")
endif()
set(common -G Ninja ${projectCompilerArgs} ${toolArgs} -DCMAKE_BUILD_TYPE=Release
    -DBUILD_TESTING=OFF -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF)
set(name X2Game)
set(projectRoot "${PANGU_TEST_ROOT}/${name}")
file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Projects/${name}" DESTINATION "${PANGU_TEST_ROOT}" PATTERN Build EXCLUDE)
file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Templates/PanguProject/CMakeLists.txt" DESTINATION "${projectRoot}")
set(label External)
set(module "${projectRoot}/Source/${name}")
file(COPY "${projectFixtures}/GameEntryFixture.h" DESTINATION "${module}")
configure_file("${projectFixtures}/GameEntryModule.cpp.in" "${module}/${name}Module.cpp" @ONLY)
file(WRITE "${projectRoot}/Engine.commit" "${sharedRevision}\n")
# 默认生产根直接拥有 Foundation，项目图通过导入目标完成独立部署。
set(defaultBinary "${PANGU_TEST_ROOT}/Default")
_pangu_run_project_command(
    PASS
    ""
    ${configureTemplate}
    -S
    "${projectRoot}"
    -B
    "${defaultBinary}"
    ${common}
    "-DPANGU_ENGINE_SOURCE_DIR=${sharedSource}"
)
if(CMAKE_HOST_WIN32)
    set(platformRoot "${sharedSource}/Build/Windows")
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    set(platformRoot "${templateHome}/PanguEngineBuild/macOS")
else()
    set(platformRoot "${templateHome}/PanguEngineBuild/Linux")
endif()
file(REAL_PATH "${platformRoot}/Game/Monolithic/Release" expectedEngine)
load_cache("${defaultBinary}" READ_WITH_PREFIX project_ PANGU_ENGINE_BUILD_ROOT)
file(REAL_PATH "${project_PANGU_ENGINE_BUILD_ROOT}" actualEngine)
if(NOT expectedEngine STREQUAL actualEngine)
    message(FATAL_ERROR "Unexpected template Engine root: ${actualEngine}, expected ${expectedEngine}")
endif()
file(READ "${actualEngine}/CMakeFiles/TargetDirectories.txt" engineTargets)
file(READ "${defaultBinary}/CMakeFiles/TargetDirectories.txt" projectTargets)
_pangu_require_test_text("${engineTargets}" "${actualEngine}/Targets/Source/Runtime/Foundation/CMakeFiles/PanguFoundation.dir")
_pangu_reject_test_text("${projectTargets}" "CMakeFiles/PanguFoundation.dir")
set(binary "${defaultBinary}")
_pangu_build_project_fixture(X2GameForGame)
_pangu_run_project_command(FAIL "game External start X2Game FailStart" "${binary}/Bin/X2Game${suffix}" --scene FailStart)
_pangu_require_test_text("${commandOutput}" "X2Game activated")
_pangu_run_project_command(PASS "X2GameForGame" "${CMAKE_COMMAND}" --build "${binary}" --target help)
foreach(other IN ITEMS X1GameForGame OriginGameForGame)
    _pangu_reject_test_text("${commandOutput}" "${other}")
endforeach()
_pangu_build_project_fixture(X2GameDeployGame)
file(RENAME "${binary}/Deploy" "${PANGU_TEST_ROOT}/MovedPackage")
file(RENAME "${projectRoot}" "${PANGU_TEST_ROOT}/MovedSource")
_pangu_run_project_command(FAIL "game External start X2Game FailStart"
    "${PANGU_TEST_ROOT}/MovedPackage/X2Game${suffix}" --scene FailStart)
_pangu_require_test_text("${commandOutput}" "X2Game activated")
_pangu_require_test_text("${commandOutput}" "EngineHost closed")
if(CMAKE_HOST_WIN32)
    _pangu_run_project_command(PASS "game External present requested"
        "${PANGU_TEST_ROOT}/MovedPackage/X2Game${suffix}" --scene Present)
    _pangu_require_test_text("${commandOutput}" "EngineHost closed")
endif()
