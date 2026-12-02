include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/PanguBuildLayout.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/PanguPlugins.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/PanguTesting.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/Platform/Common/Module.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/PanguApplication.cmake")

function(pangu_add_linked_project_host targetName gameTarget gameModule)
    get_property(PANGU_TARGET_KIND GLOBAL PROPERTY PANGU_LAYOUT_KIND)
    get_property(hostContext GLOBAL PROPERTY PANGU_LAYOUT_GRAPH_CONTEXT)
    if(WIN32 OR LINUX OR (APPLE AND NOT IOS))
        set(projectGraphicsHost ON)
    endif()
    pangu_owned_build_root(hostRoot project)
    set(projectHostTarget "${targetName}")
    set(projectGameTarget "${gameTarget}")
    set(projectGameModule "${gameModule}")
    set(projectHostModules "${gameTarget};${ARGN}")
    pangu_add_owned_subdirectory(
        SOURCE_DIR "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/Runtime/ProjectHost"
        OWNER project
        RELATIVE_BINARY_DIR "Source/Runtime/${targetName}"
    )
endfunction()

macro(pangu_add_projects)
    cmake_parse_arguments(panguProjectArgs "" "ENGINE_ROOT;PROJECT" "" ${ARGN})
    if(
        "${panguProjectArgs_ENGINE_ROOT}"
            STREQUAL
            ""
        OR panguProjectArgs_UNPARSED_ARGUMENTS
        OR panguProjectArgs_KEYWORDS_MISSING_VALUES
    )
        message(FATAL_ERROR "pangu_add_projects requires ENGINE_ROOT and accepts an optional PROJECT")
    endif()
    if(APPLE)
        _pangu_enable_apple_graphics_languages()
    endif()
    _pangu_add_projects("${panguProjectArgs_ENGINE_ROOT}" "${panguProjectArgs_PROJECT}")
    unset(panguProjectArgs_ENGINE_ROOT)
    unset(panguProjectArgs_PROJECT)
endmacro()

function(_pangu_add_projects engineRoot selectedProject)
    # 项目子目录沿用该变量定位所选 Engine 的插件目录。
    set(arg_ENGINE_ROOT "${engineRoot}")
    set(selection)
    if(ANDROID AND PANGU_ANDROID_PROJECT AND "${selectedProject}" STREQUAL "")
        file(REAL_PATH "${engineRoot}/Projects" projectsDirectory)
        file(REAL_PATH "${PANGU_ANDROID_PROJECT}" selectedDirectory)
        cmake_path(GET selectedDirectory PARENT_PATH parentDirectory)
        if(NOT projectsDirectory STREQUAL parentDirectory)
            message(
                FATAL_ERROR
                "External Android packages require the project entry point for Monolithic or Gradle's external Modular graph"
            )
        endif()
        set(selectedProject "${PANGU_ANDROID_PROJECT}")
    endif()
    if(NOT "${selectedProject}" STREQUAL "")
        cmake_path(ABSOLUTE_PATH selectedProject BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
        set(selection
            --project
            "${selectedProject}"
        )
    else()
        file(GLOB manifests CONFIGURE_DEPENDS "${engineRoot}/Projects/*/Project.toml")
    endif()
    pangu_prepare_build_tool(tool)
    execute_process(
        COMMAND
            "${tool}" projects --engine-root "${engineRoot}" ${selection}
        OUTPUT_VARIABLE projects
        ERROR_VARIABLE error
        RESULT_VARIABLE status
    )
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "Cannot load projects: ${error}")
    endif()
    get_property(PANGU_TARGET_KIND GLOBAL PROPERTY PANGU_LAYOUT_KIND)
    add_custom_target("Pangu${PANGU_TARGET_KIND}" ALL)
    get_property(hostContext GLOBAL PROPERTY PANGU_LAYOUT_GRAPH_CONTEXT)
    if((WIN32 OR LINUX OR (APPLE AND NOT IOS)) AND PANGU_TARGET_KIND STREQUAL "Game")
        set(projectGraphicsHost ON)
    endif()
    if(NOT PANGU_SHARED_HOST_CONSUMER)
        pangu_require_game_application()
        pangu_owned_build_root(hostRoot engine)
        pangu_add_owned_subdirectory(
            SOURCE_DIR "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/Runtime/ProjectHost"
            OWNER engine
            RELATIVE_BINARY_DIR Source/Runtime/ProjectHost
        )
    endif()
    add_dependencies("Pangu${PANGU_TARGET_KIND}" PanguProjectHost)
    string(JSON count LENGTH "${projects}")
    if(count EQUAL 0)
        return()
    endif()
    math(EXPR last "${count} - 1")
    foreach(index RANGE ${last})
        foreach(
            field
            IN
            ITEMS
                name
                root
                manifest
                game
                editor
        )
            string(
                JSON ${field}
                GET "${projects}"
                ${index}
                ${field}
            )
        endforeach()
        set_property(
            DIRECTORY
            APPEND
            PROPERTY
                CMAKE_CONFIGURE_DEPENDS
                    "${manifest}"
        )
        if(CMAKE_SYSTEM_NAME MATCHES "^(Windows|Android)$")
            set(platformRoot "${root}/Build/${CMAKE_SYSTEM_NAME}")
        else()
            set(platform "${CMAKE_SYSTEM_NAME}")
            if(platform STREQUAL Darwin)
                set(platform macOS)
            endif()
            set(platformRoot "$ENV{HOME}/PanguProjectBuild/${name}/${platform}")
        endif()
        string(
            JSON requests
            GET "${projects}"
            ${index}
            plugins
        )
        pangu_add_project_directory(
            SOURCE_DIR "${root}"
            NAME "${name}"
            BUILD_ROOT "${platformRoot}"
            ENTRY_DIR "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/PanguProject"
        )
    endforeach()
endfunction()
