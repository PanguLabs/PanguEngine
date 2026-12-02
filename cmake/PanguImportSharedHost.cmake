include("${CMAKE_CURRENT_LIST_DIR}/PanguPlatform.cmake")
if(
    NOT (
        WIN32
        OR LINUX
        OR (
            APPLE
            AND NOT IOS
        )
    )
    OR NOT CMAKE_GENERATOR
        STREQUAL
        "Ninja"
    OR NOT PANGU_TARGET_KIND
        STREQUAL
        expectedKind
    OR NOT PANGU_LINK_MODE
        STREQUAL
        "Modular"
)
    message(FATAL_ERROR "Shared ${expectedKind} projects require a desktop host / Ninja / ${expectedKind} / Modular")
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
include("${CMAKE_CURRENT_LIST_DIR}/PanguEngineRevision.cmake")
file(REAL_PATH "${PANGU_PROJECT_MANIFEST}" PANGU_PROJECT_MANIFEST)
pangu_validate_project_lock("${PANGU_ENGINE_SOURCE_DIR}" "${PANGU_PROJECT_MANIFEST}")
include("${CMAKE_CURRENT_LIST_DIR}/PanguSharedHost.cmake")
include("${PANGU_ENGINE_BUILD_ROOT}/Generated/Shared${expectedKind}/Config.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/PanguRuntimeDeployment.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/PanguProjects.cmake")
set(PANGU_SHARED_HOST_CONSUMER ON)
set(PANGU_SOURCE_OWNER project)
set_property(
    GLOBAL
    PROPERTY
        PANGU_LAYOUT_KIND
            "${expectedKind}"
)
set_property(
    GLOBAL
    PROPERTY
        PANGU_LAYOUT_ENGINE_SOURCE
            "${PANGU_ENGINE_SOURCE_DIR}"
)
set_property(
    GLOBAL
    PROPERTY
        PANGU_LAYOUT_ENGINE_BUILD
            "${PANGU_ENGINE_BUILD_ROOT}"
)
set_property(
    GLOBAL
    PROPERTY
        PANGU_LAYOUT_PER_TARGET
            ON
)
# 开发宿主根据自己的布局在所选项目下查找 Project.run.json。
set_property(
    GLOBAL
    PROPERTY
        PANGU_LAYOUT_GRAPH_CONTEXT
            Native
)
pangu_add_projects(ENGINE_ROOT "${PANGU_ENGINE_SOURCE_DIR}" PROJECT "${PANGU_PROJECT_MANIFEST}")
