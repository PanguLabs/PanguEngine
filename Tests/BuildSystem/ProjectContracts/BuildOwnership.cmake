cmake_minimum_required(VERSION 4.0)
set(testKind Game)
set(testPreset windows-game-modular)
include("${projectFixtures}/ProjectTestHelpers.cmake")
_pangu_begin_test_run("${PANGU_TEST_ROOT}")
find_program(nativeNinja NAMES ninja REQUIRED)
set(ninjaDirectory "${PANGU_TEST_ROOT}/ProducerNinja")
file(MAKE_DIRECTORY "${ninjaDirectory}")
file(COPY_FILE "${nativeNinja}" "${ninjaDirectory}/ninja.exe")
set(originalPath "$ENV{PATH}")
set(ENV{PATH} "${ninjaDirectory};${originalPath}")
set(sharedProjectLegacyBuiltIn OriginGame)
set(sharedProjectLegacyExternal X1Game)
include("${projectFixtures}/SharedProjectFixture.cmake")
set(ENV{PATH} "${originalPath}")
find_program(python NAMES python REQUIRED)
set(driver "${PANGU_TEST_ROOT}/ProjectBuildOwnership.py")
file(COPY_FILE "${CMAKE_CURRENT_LIST_DIR}/ProjectBuildOwnership.py" "${driver}")
file(COPY_FILE "${projectFixtures}/NinjaActions.py" "${PANGU_TEST_ROOT}/NinjaActions.py")
set(origin "${engine}/Projects/OriginGame")
set(bProject "${origin}/Build/Windows/Game/Modular")
# 屏障位于真实生产链接与消费部署命令内。父进程控制释放，只修改本轮独占的夹具。
set(producer [=[
add_custom_command(TARGET PanguFoundation POST_BUILD
    COMMAND [==[@python@]==] [==[@driver@]==] producer "${CMAKE_BINARY_DIR}" VERBATIM)
]=])
string(CONFIGURE "${producer}" producer @ONLY)
file(APPEND "${engine}/Source/Runtime/Foundation/CMakeLists.txt" "\n${producer}")
set(writer [=[
file(APPEND "${CMAKE_BINARY_DIR}/configure.count" "configured\n")
add_custom_target(OwnershipWriter COMMAND "${CMAKE_COMMAND}" -E touch "${CMAKE_BINARY_DIR}/writer.entered")
]=])
file(APPEND "${engine}/CMakeLists.txt" "\n${writer}")
file(MAKE_DIRECTORY "${origin}/cmake/PanguProject")
file(APPEND "${origin}/cmake/PanguProject/Project.cmake" "\n${writer}")
set(deploy "${engine}/cmake/DeployProjectGame.cmake.in")
file(READ "${deploy}" recipe)
string(REPLACE [[include("${state}/Runtime.cmake")]]
    "execute_process(COMMAND [==[${python}]==] [==[${driver}]==] deploy [==[${binary}]==] COMMAND_ERROR_IS_FATAL ANY)\ninclude(\"\${state}/Runtime.cmake\")" recipe "${recipe}")
file(WRITE "${deploy}" "${recipe}")
file(APPEND "${external}/Project.toml" "\ngame = [{ id = 'fixture.headers', modules = [] }]\n")
file(APPEND "${origin}/Project.toml" "\n[plugins]\ngame = [{ id = 'fixture.headers', modules = [] }]\n")
# 用同一个 Engine 源目录和正式配置根生成一个仍使用原生 Ninja 的旧 cache。
set(legacy "${engine}/Build/Windows/Editor/Modular/Release")
file(READ "${engine}/CMakeLists.txt" modern)
file(WRITE "${engine}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 4.0)
project(OldProducer LANGUAGES CXX)
include(cmake/PanguPlatform.cmake)
include(cmake/PanguBuildLayout.cmake)
pangu_claim_standalone_engine_config_root()
file(WRITE "${CMAKE_BINARY_DIR}/Legacy.cpp" "int Legacy() { return 3; }\n")
add_library(Legacy STATIC "${CMAKE_BINARY_DIR}/Legacy.cpp")
]=])
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" --preset windows -S "${engine}" -B "${legacy}")
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" --build "${legacy}" --target Legacy)
file(WRITE "${engine}/CMakeLists.txt" "${modern}")
execute_process(COMMAND git -C "${engine}" add -- cmake Source/Runtime Projects COMMAND_ERROR_IS_FATAL ANY)
_pangu_pin_fixture_revision()
file(SHA256 "${legacy}/CMakeCache.txt" oldCache)
file(SHA256 "${legacy}/Legacy.lib" oldProduct)
_pangu_run_project_command(FAIL "configuration root migration" "${CMAKE_COMMAND}" -S "${engine}/cmake/ProjectConsumer"
    -B "${PANGU_TEST_ROOT}/OldProject" -G Ninja ${projectCompilerArgs} -DCMAKE_BUILD_TYPE=Release
    -DPANGU_TARGET_KIND=Editor -DPANGU_LINK_MODE=Modular "-DPANGU_ENGINE_SOURCE_DIR=${engine}"
    "-DPANGU_ENGINE_BUILD_ROOT=${legacy}" "-DPANGU_PROJECT_MANIFEST=${origin}/Project.toml")
file(SHA256 "${legacy}/CMakeCache.txt" cache)
file(SHA256 "${legacy}/Legacy.lib" product)
if(NOT cache STREQUAL oldCache OR NOT product STREQUAL oldProduct OR EXISTS "${legacy}/EngineBuildIdentity.cmake")
    message(FATAL_ERROR "Sharing an old native Ninja cache modified the legacy Engine")
endif()
function(_pangu_configure_ownership_project manifest root config)
    file(MAKE_DIRECTORY "${root}/.cmake/api/v1/query")
    file(TOUCH "${root}/.cmake/api/v1/query/codemodel-v2")
    _pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -S "${engine}/cmake/ProjectConsumer" -B "${root}"
        -G Ninja ${projectCompilerArgs} "-DCMAKE_BUILD_TYPE=${config}" -DPANGU_TARGET_KIND=Game -DPANGU_LINK_MODE=Modular
        "-DPANGU_ENGINE_SOURCE_DIR=${engine}" "-DPANGU_PROJECT_MANIFEST=${manifest}/Project.toml"
        "-DPANGU_META_HOST_BUILD_ROOT=${PANGU_META_HOST_BUILD_ROOT}"
        "-DPANGU_META_TOOL_SOURCE_DIR=${PANGU_SOURCE_ROOT}/BuildTools/PanguMetaTool")
endfunction()
_pangu_configure_ownership_project("${external}" "${projectBinary}" Release)
_pangu_configure_ownership_project("${origin}" "${bProject}/Release" Release)
_pangu_configure_ownership_project("${origin}" "${bProject}/Debug" Debug)
_pangu_run_project_command(PASS "" "${python}" "${driver}" exercise "${CMAKE_COMMAND}" "${binary}"
    "${projectBinary}" "${bProject}" "${PANGU_TEST_ROOT}" "${engine}" "${engine}/Source/Runtime/Foundation/Private/Error.cpp")

set(cwd "${PANGU_TEST_ROOT}/RunOriginGame")
file(MAKE_DIRECTORY "${cwd}")
file(WRITE "${cwd}/observe-scenes" "")
_pangu_run_project_command(PASS "Normal exit 0" powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass
    -File "${PANGU_SOURCE_ROOT}/Tests/Renderer/Acceptance/ObserveWin32.ps1"
    -Executable "${bProject}/Release/Deploy/PanguGame.exe" -WorkingDirectory "${cwd}" -LinkMode Modular
    -Target FirstTriangle -Scene triangle -VerifyPackage)
