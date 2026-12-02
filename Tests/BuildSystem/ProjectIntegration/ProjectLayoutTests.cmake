cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/ProjectTestHelpers.cmake")
set(graph "${PANGU_TEST_ROOT}/Graph")
set(binary "${PANGU_TEST_ROOT}/Native")
file(MAKE_DIRECTORY "${graph}")
file(
    WRITE "${graph}/CMakeLists.txt"
    [=[
cmake_minimum_required(VERSION 4.0)
project(Layout LANGUAGES C CXX)
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "Layout fixture requires Clang")
endif()
set(CMAKE_CXX_STANDARD 23)
add_subdirectory("${PANGU_ENGINE_SOURCE_DIR}" Engine)
pangu_prepare_build_tool(tool)
file(WRITE "${CMAKE_BINARY_DIR}/tool.txt" "${tool}")
foreach(name IN ITEMS Alpha Beta)
    pangu_add_project_directory(SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/${name}" BUILD_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../${name}Build" NAME "${name}")
endforeach()
]=]
)
foreach(name IN ITEMS Alpha Beta)
    file(MAKE_DIRECTORY "${graph}/${name}")
    file(WRITE "${graph}/${name}/Main.cpp" "int main() { return 0; }\n")
    file(
        WRITE "${graph}/${name}/CMakeLists.txt"
        "cmake_minimum_required(VERSION 4.0)\nadd_executable(${name} Main.cpp)\ntarget_link_libraries(${name} PRIVATE Pangu::Module)\npangu_meta_host_catalog(TARGET ${name})\n"
    )
endforeach()
set(configureOptions
    -G
    Ninja
    ${projectCompilerArgs}
    "-DPANGU_ENGINE_SOURCE_DIR=${PANGU_ENGINE_SOURCE_DIR}"
    "-DPANGU_META_HOST_BUILD_ROOT=${PANGU_META_HOST_BUILD_ROOT}"
    -DCMAKE_BUILD_TYPE=Release
    -DBUILD_TESTING=OFF
    -DPANGU_TARGET_KIND=Game
    -DPANGU_LINK_MODE=Monolithic
)
set(configure
    "${CMAKE_COMMAND}"
    -S
    "${graph}"
    -B
    "${binary}"
    ${configureOptions}
)
_pangu_run_project_command(PASS "" ${configure})
file(READ "${binary}/tool.txt" tool)
set(layout
    "${tool}"
    layout
    --engine-source
    "${PANGU_ENGINE_SOURCE_DIR}"
    --project-source
    "${graph}"
    --engine-build
    "${PANGU_TEST_ROOT}/ModeCheck"
    --project-build
    "${PANGU_TEST_ROOT}/ModeCheck"
    --config
    Release
)
foreach(
    case
    IN
    ITEMS
        "Windows/Modular/Editor"
        "Linux/Modular/Editor"
        "Darwin/Modular/Editor"
        "Android/Monolithic/Game"
        "iOS/Monolithic/Game"
        "Linux/Monolithic/Game"
)
    string(
        REPLACE "/"
        ";"
        fields
        "${case}"
    )
    list(GET fields 0 platform)
    list(GET fields 1 mode)
    list(GET fields 2 expected)
    _pangu_run_project_command(
        PASS
        ""
        ${layout}
        --platform
        "${platform}"
        --mode
        "${mode}"
    )
    string(JSON kind GET "${commandStdout}" kind)
    if(NOT kind STREQUAL expected)
        message(FATAL_ERROR "Wrong default kind for ${case}: ${kind}")
    endif()
endforeach()
foreach(mode IN ITEMS Modular Monolithic)
    _pangu_run_project_command(
        PASS
        ""
        ${layout}
        --platform
        Windows
        --mode
        "${mode}"
        --kind
        Game
    )
endforeach()
_pangu_run_project_command(
    FAIL
    "Unsupported Pangu target"
    ${layout}
    --platform
    Windows
    --mode
    Monolithic
    --kind
    Editor
)
foreach(platform IN ITEMS Android iOS)
    _pangu_run_project_command(
        FAIL
        "Unsupported Pangu target"
        ${layout}
        --platform
        "${platform}"
        --mode
        Modular
        --kind
        Editor
    )
endforeach()
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    --build
    "${binary}"
    --target
    Alpha
    Beta
)
foreach(name IN ITEMS Alpha Beta)
    file(
        GLOB_RECURSE objects
        "${PANGU_TEST_ROOT}/${name}Build/*Main.cpp.obj"
        "${PANGU_TEST_ROOT}/${name}Build/*Main.cpp.o"
    )
    file(GLOB_RECURSE catalogs "${PANGU_TEST_ROOT}/${name}Build/*StaticModuleCatalog.gen.cpp")
    file(GLOB_RECURSE graphs "${PANGU_TEST_ROOT}/${name}Build/build.ninja")
    if(NOT objects OR NOT catalogs OR graphs OR NOT EXISTS "${binary}/build.ninja")
        message(
            FATAL_ERROR
            "Wrong physical owner for ${name}: objects=${objects}, catalogs=${catalogs}, graphs=${graphs}"
        )
    endif()
endforeach()
list(GET catalogs 0 catalog)
file(SHA256 "${catalog}" hashBefore)
file(
    TIMESTAMP "${catalog}"
    timeBefore
    "%s%f"
    UTC
)
set(secondGraph "${PANGU_TEST_ROOT}/OtherGraph")
file(
    COPY
        "${graph}/CMakeLists.txt"
        "${graph}/Beta"
    DESTINATION "${secondGraph}"
)
file(READ "${secondGraph}/CMakeLists.txt" project)
string(
    REPLACE "foreach(name IN ITEMS Alpha Beta)"
    "foreach(name IN ITEMS Beta)"
    project
    "${project}"
)
file(WRITE "${secondGraph}/CMakeLists.txt" "${project}")
_pangu_run_project_command(
    FAIL
    "owner"
    "${CMAKE_COMMAND}"
    -S
    "${secondGraph}"
    -B
    "${PANGU_TEST_ROOT}/OtherBinary"
    ${configureOptions}
)
_pangu_require_test_text("${commandOutput}" "${graph}/Beta")
_pangu_require_test_text("${commandOutput}" "${secondGraph}/Beta")
file(SHA256 "${catalog}" hashAfter)
file(
    TIMESTAMP "${catalog}"
    timeAfter
    "%s%f"
    UTC
)
if(NOT hashBefore STREQUAL hashAfter OR NOT timeBefore STREQUAL timeAfter)
    message(FATAL_ERROR "Conflicting project modified an existing catalog")
endif()

if(CMAKE_HOST_WIN32)
    set(platform windows)
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    set(platform macos)
else()
    set(platform linux)
endif()
set(native "${PANGU_TEST_ROOT}/Engine/Game/Modular/Release/Native")
# 独立的 Native 图不得声明真实 Projects 的输出所有权。
set(nativeSource "${PANGU_TEST_ROOT}/NativeSource")
include("${CMAKE_CURRENT_LIST_DIR}/../NativeEngineFixture.cmake")
_pangu_prepare_native_engine_fixture("${PANGU_ENGINE_SOURCE_DIR}" "${nativeSource}" nativeToolArgs)
set(nativeConfigure
    "${CMAKE_COMMAND}"
    --preset
    "${platform}-game-modular"
    -S
    "${nativeSource}"
    ${nativeToolArgs}
    -DBUILD_TESTING=OFF
    -B
    "${native}"
)
_pangu_run_project_command(PASS "" ${nativeConfigure})
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    --build
    "${native}"
    --target
    PanguThirdPartyFmt
)
file(SHA256 "${native}/build.ninja" nativeNinja)
set(retired "${PANGU_TEST_ROOT}/Engine/Foreign/Game/Modular/Release")
_pangu_run_project_command(
    FAIL
    "Desktop Foreign build trees are retired"
    ${nativeConfigure}
    -B
    "${retired}"
)
_pangu_require_test_text("${commandOutput}" "build --project")
_pangu_run_project_command(
    FAIL
    "Desktop Foreign build trees are retired"
    ${nativeConfigure}
    -B
    "${PANGU_TEST_ROOT}/RetiredCache"
    "-DPANGU_CONFIGURED_ENGINE_GRAPH:INTERNAL=Foreign"
)
if(EXISTS "${retired}/build.ninja" OR EXISTS "${PANGU_TEST_ROOT}/RetiredCache/build.ninja")
    message(FATAL_ERROR "A retired desktop graph was regenerated")
endif()
_pangu_run_project_command(
    FAIL
    "PANGU_EXTERNAL_PROJECT is reserved for mobile builds"
    ${nativeConfigure}
    "-DPANGU_EXTERNAL_PROJECT=${graph}/Alpha"
)
file(STRINGS "${native}/CMakeCache.txt" externalSelection REGEX "^PANGU_EXTERNAL_PROJECT:[^=]+=.+$")
file(STRINGS "${native}/CMakeCache.txt" nativeGraph REGEX "^PANGU_CONFIGURED_ENGINE_GRAPH:INTERNAL=Native$")
file(SHA256 "${native}/build.ninja" afterRejectedNinja)
if(externalSelection OR NOT nativeGraph OR NOT nativeNinja STREQUAL afterRejectedNinja)
    message(FATAL_ERROR "Rejected external selection persisted in the Native graph")
endif()
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    --build
    "${native}"
    --target
    PanguThirdPartyFmt
)
