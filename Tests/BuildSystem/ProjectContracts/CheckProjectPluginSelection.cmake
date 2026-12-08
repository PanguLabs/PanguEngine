set(fixture "${PANGU_TEST_ROOT}/Fixture")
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
set(selectionCheck [=[
pangu_resolve_project_plugins(OUT selected PROJECT "${PANGU_PROJECT_NAME}" KIND "${PANGU_TARGET_KIND}")
if(NOT selected STREQUAL EXPECT_PLUGIN)
    message(FATAL_ERROR "${PANGU_PROJECT_NAME} ${PANGU_TARGET_KIND} selected '${selected}', expected '${EXPECT_PLUGIN}'")
endif()
get_target_property(deps "${projectTarget}" MANUALLY_ADDED_DEPENDENCIES)
if("Unselected" IN_LIST deps OR (EXPECT_PLUGIN AND NOT EXPECT_PLUGIN IN_LIST deps)
    OR (NOT EXPECT_PLUGIN AND "X1Inspector" IN_LIST deps))
    message(FATAL_ERROR "Unexpected target dependencies for ${PANGU_PROJECT_NAME}: ${deps}")
endif()
]=])
file(APPEND "${x1}/cmake/PanguProject/Project.cmake" "\n${selectionCheck}\n")
set(x2 "${fixture}/Projects/X2Game")
file(MAKE_DIRECTORY "${x2}/cmake/PanguProject")
file(WRITE "${x2}/cmake/PanguProject/Project.cmake" "${selectionCheck}")

include("${projectFixtures}/../NativeEngineFixture.cmake")
include("${projectFixtures}/CheckProjectConsumerGraph.cmake")
_pangu_prepare_native_engine_fixture("${PANGU_ENGINE_SOURCE_DIR}" "${fixture}" selectionToolArgs Shaders)
function(check kind mode expected result diagnostic)
    set(producer "${PANGU_TEST_ROOT}/Engine-${kind}")
    foreach(name IN ITEMS X1Game X2Game)
        if(name STREQUAL X2Game AND NOT result STREQUAL "PASS")
            break()
        endif()
        set(wanted "${expected}")
        if(name STREQUAL X2Game)
            set(wanted "${expectedX2}")
        endif()
        set(binary "${PANGU_TEST_ROOT}/Consumer/${kind}/${name}")
        _pangu_run_project_command("${result}" "${diagnostic}"
            "${CMAKE_COMMAND}" -G Ninja -S "${fixture}/cmake/ProjectConsumer" -B "${binary}"
            ${projectCompilerArgs} ${selectionToolArgs} "-DPANGU_ENGINE_SOURCE_DIR=${fixture}"
            "-DPANGU_ENGINE_BUILD_ROOT=${producer}" "-DPANGU_PROJECT_MANIFEST=${fixture}/Projects/${name}/Project.toml"
            -DBUILD_TESTING=OFF -DCMAKE_BUILD_TYPE=Release "-DPANGU_LINK_MODE=${mode}" "-DPANGU_TARGET_KIND=${kind}"
            "-DEXPECT_PLUGIN=${wanted}")
        if(result STREQUAL "PASS")
            _pangu_check_project_consumer_graph("${binary}" "${producer}")
        endif()
    endforeach()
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
        "${PANGU_TEST_ROOT}/Consumer/Game/X1Game"
        --target
        CatalogProbe
    )
    file(GLOB_RECURSE catalogs "${PANGU_TEST_ROOT}/Consumer/Game/X1Game/StaticModuleCatalog.gen.cpp")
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
