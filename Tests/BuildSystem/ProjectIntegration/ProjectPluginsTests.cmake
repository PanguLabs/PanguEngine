cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/ProjectTestHelpers.cmake")
set(fixture "${PANGU_TEST_ROOT}/F")
foreach(name IN ITEMS X1Game X2Game)
    file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Projects/${name}" DESTINATION "${fixture}/Projects" PATTERN Build EXCLUDE)
endforeach()
set(x1 "${fixture}/Projects/X1Game")
set(inspector "${x1}/Plugins/Inspector")
set(unused "${inspector}/Extra")
file(MAKE_DIRECTORY "${unused}")
foreach(file IN ITEMS CMakeLists.txt X1InspectorModule.h X1InspectorModule.cpp)
    file(READ "${inspector}/${file}" content)
    string(
        REPLACE X1Inspector
        Unselected
        content
        "${content}"
    )
    string(
        REPLACE X1INSPECTOR
        UNSELECTED
        content
        "${content}"
    )
    string(
        REPLACE pg::inspector
        pg::unselected
        content
        "${content}"
    )
    string(
        REPLACE X1Inspector
        Unselected
        output
        "${file}"
    )
    file(WRITE "${unused}/${output}" "${content}")
endforeach()
file(APPEND "${inspector}/CMakeLists.txt" "\nadd_subdirectory(Extra)\n")
file(MAKE_DIRECTORY "${x1}/cmake/PanguProject")
file(
    WRITE "${x1}/cmake/PanguProject/Project.cmake"
    [=[
if(PANGU_LINK_MODE STREQUAL Monolithic)
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/Host.cpp" "int main() {}\n")
    add_executable(CatalogProbe "${CMAKE_CURRENT_BINARY_DIR}/Host.cpp")
    pangu_resolve_project_plugins(OUT plugins PROJECT X1Game KIND Game)
    pangu_meta_host_catalog(TARGET CatalogProbe MODULES X1Game_X1Game ${plugins})
    target_link_libraries(CatalogProbe PRIVATE PanguBuildOptions Pangu::Module X1Game_X1Game ${plugins})
endif()
]=]
)
file(
    WRITE "${fixture}/CMakeLists.txt"
    [=[
cmake_minimum_required(VERSION 4.0)
project(ProjectPlugins LANGUAGES C CXX)
add_subdirectory("${PANGU_ENGINE_SOURCE_DIR}" Engine EXCLUDE_FROM_ALL)
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguProjects.cmake")
set(ENV{HOME} "${CMAKE_CURRENT_SOURCE_DIR}")
pangu_add_projects(ENGINE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
foreach(name IN ITEMS X1Game X2Game)
    pangu_resolve_project_plugins(OUT selected PROJECT "${name}" KIND "${PANGU_TARGET_KIND}")
    set(expected "${EXPECT_X2}")
    if(name STREQUAL "X1Game")
        set(expected "${EXPECT_X1}")
    endif()
    if(NOT "${selected}" STREQUAL "${expected}")
        message(FATAL_ERROR "${name} ${PANGU_TARGET_KIND} selected '${selected}', expected '${expected}'")
    endif()
    get_target_property(deps "${name}For${PANGU_TARGET_KIND}" MANUALLY_ADDED_DEPENDENCIES)
    if("Unselected" IN_LIST deps OR (expected AND NOT expected IN_LIST deps) OR (NOT expected AND "X1Inspector" IN_LIST deps))
        message(FATAL_ERROR "Unexpected target dependencies for ${name}: ${deps}")
    endif()
endforeach()
]=]
)
function(
    check
    kind
    mode
    expected
    result
    diagnostic
)
    _pangu_run_project_command(
        "${result}"
        "${diagnostic}"
        "${CMAKE_COMMAND}"
        -G
        Ninja
        -S
        "${fixture}"
        -B
        "${PANGU_TEST_ROOT}/${kind}"
        ${projectCompilerArgs}
        "-DPANGU_ENGINE_SOURCE_DIR=${PANGU_ENGINE_SOURCE_DIR}"
        "-DPANGU_META_HOST_BUILD_ROOT=${PANGU_META_HOST_BUILD_ROOT}"
        -DBUILD_TESTING=OFF
        -DCMAKE_BUILD_TYPE=Release
        "-DPANGU_LINK_MODE=${mode}"
        "-DPANGU_TARGET_KIND=${kind}"
        "-DEXPECT_X1=${expected}"
        "-DEXPECT_X2=${expectedX2}"
    )
endfunction()
check(Editor Modular X1Inspector PASS "")
set(alias "${fixture}/OwnedDirectoryAlias")
if(CMAKE_HOST_WIN32)
    file(
        TO_NATIVE_PATH
        "${unused}"
        linkTarget
    )
else()
    set(linkTarget "${unused}")
endif()
file(
    CREATE_LINK
        "${linkTarget}"
        "${alias}"
    SYMBOLIC
)
file(READ "${inspector}/CMakeLists.txt" normalProvider)
string(
    REPLACE "add_subdirectory(Extra)"
    "add_subdirectory([=[${alias}]=] Extra)"
    aliasProvider
    "${normalProvider}"
)
file(WRITE "${inspector}/CMakeLists.txt" "${aliasProvider}")
check(Editor Modular X1Inspector PASS "")
file(
    WRITE "${inspector}/CMakeLists.txt"
    "${normalProvider}\n"
    "pangu_meta_module(TARGET X1Game_X1Game ID dummy ID_HEADER unused.h QUERY dummy HEADER unused.h)\n"
)
check(Editor Modular X1Inspector FAIL "cannot register X1Game_X1Game")
file(WRITE "${inspector}/CMakeLists.txt" "${normalProvider}")
check(Game Monolithic "" PASS "")
function(read_catalog output)
    _pangu_run_project_command(
        PASS
        ""
        "${CMAKE_COMMAND}"
        --build
        "${PANGU_TEST_ROOT}/Game"
        --target
        CatalogProbe
    )
    file(GLOB_RECURSE catalogs "${fixture}/StaticModuleCatalog.gen.cpp")
    list(FILTER catalogs INCLUDE REGEX "/CatalogProbe/Private/")
    list(GET catalogs 0 catalog)
    file(READ "${catalog}" generated)
    set("${output}" "${generated}" PARENT_SCOPE)
endfunction()
read_catalog(generated)
if(generated MATCHES "pg::(inspector|unselected)::QueryModule")
    message(FATAL_ERROR "Unexpected plugin in default Game Catalog: ${generated}")
endif()
file(READ "${x1}/Project.toml" editorManifest)
string(
    REPLACE "editor ="
    "game ="
    gameManifest
    "${editorManifest}"
)
file(WRITE "${x1}/Project.toml" "${gameManifest}")
check(Game Monolithic X1Inspector PASS "")
read_catalog(generated)
if(NOT generated MATCHES "pg::inspector::QueryModule" OR generated MATCHES "pg::unselected::QueryModule")
    message(FATAL_ERROR "Unexpected static Catalog: ${generated}")
endif()
foreach(case IN ITEMS invisible missing foreign)
    if(case STREQUAL invisible)
        set(private "${fixture}/Projects/X2Game/Plugins/Private")
        file(MAKE_DIRECTORY "${private}")
        file(WRITE "${private}/Plugin.toml" "[plugin]\nid='x2.private'\n")
        file(WRITE "${private}/CMakeLists.txt" "cmake_minimum_required(VERSION 4.0)\n")
        string(
            REPLACE "x1.inspector"
            "x2.private"
            manifest
            "${gameManifest}"
        )
        set(diagnostic "X1Game Game: invisible plugin x2.private")
    elseif(case STREQUAL missing)
        string(
            REPLACE X1Inspector
            Missing
            manifest
            "${gameManifest}"
        )
        set(diagnostic "X1Game Game: plugin x1.inspector does not provide module Missing")
    else()
        file(MAKE_DIRECTORY "${x1}/Plugins/Other")
        file(WRITE "${x1}/Plugins/Other/Plugin.toml" "[plugin]\nid='x1.other'\n")
        file(WRITE "${x1}/Plugins/Other/CMakeLists.txt" "cmake_minimum_required(VERSION 4.0)\n")
        string(
            REPLACE "modules = [\"X1Inspector\"] }"
            "modules = [\"X1Inspector\"] }, { id = \"x1.other\", modules = [\"X1Inspector\"] }"
            manifest
            "${gameManifest}"
        )
        set(diagnostic "X1Game Game: plugin x1.other does not provide module X1Inspector")
    endif()
    file(WRITE "${x1}/Project.toml" "${manifest}")
    check(Game Monolithic "" FAIL "${diagnostic}")
endforeach()
set(shared "${fixture}/Plugins/Shared")
file(MAKE_DIRECTORY "${shared}")
foreach(file IN ITEMS CMakeLists.txt X1InspectorModule.h X1InspectorModule.cpp)
    file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Projects/X1Game/Plugins/Inspector/${file}" DESTINATION "${shared}")
endforeach()
file(WRITE "${shared}/Plugin.toml" "[plugin]\nid='engine.shared'\n")
string(
    REPLACE "x1.inspector"
    "engine.shared"
    manifest
    "${editorManifest}"
)
file(WRITE "${x1}/Project.toml" "${manifest}")
string(
    REPLACE X1Game
    X2Game
    manifest
    "${manifest}"
)
file(WRITE "${fixture}/Projects/X2Game/Project.toml" "${manifest}")
set(expectedX2 X1Inspector)
check(Editor Modular X1Inspector PASS "")
