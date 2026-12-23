include_guard(GLOBAL)

include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguTestBuildJobs.cmake")
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/Testing/TestWorkDirectory.cmake")

if(NOT PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE)
    set(PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE OFF)
endif()

function(_pangu_build_renderer_project target)
    set(kind Game)
    if(ARGV1 STREQUAL "Editor")
        set(kind Editor)
    endif()
    set(graphics OFF)
    set(triangle OFF)
    set(triangleLink OFF)
    set(buildType Release)
    set(meshTransform OFF)
    if(target STREQUAL "MeshTransform")
        set(meshTransform ON)
    endif()
    set(indexedMesh OFF)
    if(target STREQUAL "IndexedMesh")
        set(indexedMesh ON)
    endif()
    if(target STREQUAL "FirstFrame")
        set(graphics ON)
    elseif(target STREQUAL "FirstTriangle" OR target STREQUAL "RetainedScene" OR indexedMesh OR meshTransform)
        if(PANGU_RENDERER_TEST_TRIANGLE_LINK)
            set(triangleLink ON)
        else()
            set(triangle ON)
        endif()
        if(PANGU_RENDERER_TEST_BUILD_TYPE)
            set(buildType "${PANGU_RENDERER_TEST_BUILD_TYPE}")
        endif()
    endif()
    _pangu_begin_test_run("${PANGU_TEST_ROOT}")
    set(projectSource "${PANGU_TEST_ROOT}/Project")
    if(target STREQUAL "InputConsumer")
        file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Tests/Input/Fixtures/InputProject/" DESTINATION "${projectSource}")
    else()
        file(COPY "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Project" DESTINATION "${PANGU_TEST_ROOT}")
    endif()
    file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Projects/X2Game/Source/X2Game" DESTINATION "${projectSource}/Source")
    set(projectBuild "${PANGU_TEST_ROOT}/Build")
    set(producer "${PANGU_TEST_ROOT}/EngineBuild")

    execute_process(
        COMMAND
            git --no-optional-locks -C "${PANGU_ENGINE_SOURCE_DIR}" rev-parse --verify HEAD
        RESULT_VARIABLE revisionResult
        OUTPUT_VARIABLE engineHead
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    if(NOT revisionResult STREQUAL "0")
        message(FATAL_ERROR "Cannot read Engine HEAD (${revisionResult})")
    endif()
    file(WRITE "${projectSource}/Engine.commit" "${engineHead}\n")
    message(STATUS "Renderer Project Engine lock: ${engineHead}; local override=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}")

    set(platformArgs)
    if(CMAKE_HOST_APPLE OR CMAKE_HOST_LINUX)
        list(APPEND platformArgs "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=${CMAKE_TOOLCHAIN_FILE}")
    endif()
    if(graphics OR triangle OR triangleLink)
        string(TOUPPER "${buildType}" config)
        list(APPEND platformArgs "-DCMAKE_RUNTIME_OUTPUT_DIRECTORY_${config}:PATH=${projectBuild}/${buildType}Bin")
    endif()
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" -S "${projectSource}" -B "${projectBuild}" -G Ninja
            "-DCMAKE_C_COMPILER:FILEPATH=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER:FILEPATH=${CMAKE_CXX_COMPILER}"
            "-DCMAKE_BUILD_TYPE:STRING=${buildType}" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DBUILD_TESTING=OFF
            "-DPANGU_ENGINE_SOURCE_DIR:PATH=${PANGU_ENGINE_SOURCE_DIR}"
            "-DPANGU_ENGINE_BUILD_ROOT:PATH=${producer}" "-DPANGU_TARGET_KIND=${kind}"
            "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE:BOOL=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
            "-DPANGU_LINK_MODE:STRING=${PANGU_LINK_MODE}" "-DPANGU_RENDERER_TEST_GRAPHICS:BOOL=${graphics}"
            "-DPANGU_RENDERER_TEST_TRIANGLE:BOOL=${triangle}" "-DPANGU_RENDERER_TEST_TRIANGLE_LINK:BOOL=${triangleLink}"
            "-DPANGU_RENDERER_TEST_RETAINED_SCENE_LINK:BOOL=${PANGU_RENDERER_TEST_RETAINED_SCENE_LINK}"
            "-DPANGU_RENDERER_TEST_INDEXED_MESH:BOOL=${indexedMesh}"
            "-DPANGU_RENDERER_TEST_MESH_TRANSFORM:BOOL=${meshTransform}" ${platformArgs}
        COMMAND_ERROR_IS_FATAL ANY
    )
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" --build "${projectBuild}" --parallel "${PANGU_TEST_BUILD_JOBS}" --target "${target}"
        COMMAND_ERROR_IS_FATAL ANY
    )

    file(GLOB_RECURSE unrelatedGame "${projectBuild}/*X2GameModule.cpp.obj" "${projectBuild}/*X2GameModule.cpp.o"
        "${projectBuild}/Bin/*PanguGame-X2Game*" "${projectBuild}/Lib/*X2Game.*")
    if(unrelatedGame)
        message(FATAL_ERROR "Building ${target} produced unrelated project Game artifacts: ${unrelatedGame}")
    endif()
    set(rendererHeadless OFF)
    if(target STREQUAL CheckContext OR target STREQUAL InputConsumer)
        file(GLOB rendererLibraries "${producer}/Bin/*PanguRenderer*" "${producer}/Lib/*PanguRenderer*"
            "${producer}/Bin/*PanguWindow*" "${producer}/Lib/*PanguWindow*")
        if(rendererLibraries)
            message(FATAL_ERROR "The headless consumer built graphical artifacts: ${rendererLibraries}")
        endif()
        set(rendererHeadless ON)
    endif()
    set(rendererHeadless "${rendererHeadless}" PARENT_SCOPE)
    set(rendererProducerBuild "${producer}" PARENT_SCOPE)
    set(rendererProjectBuild "${projectBuild}" PARENT_SCOPE)
    set(rendererProjectRunRoot "${PANGU_TEST_ROOT}" PARENT_SCOPE)
endfunction()

# 每次验收有独立的 Build 目录。测试子进程退出后恢复目录，保留可复用的诊断产物。
function(_pangu_run_relocated_unix requiredModule)
    if(CMAKE_HOST_APPLE)
        set(loaderEnv
            --unset=DYLD_LIBRARY_PATH
            --unset=DYLD_FALLBACK_LIBRARY_PATH
            DYLD_PRINT_LIBRARIES=1
        )
        set(loadPrefix "dyld\\[[0-9]+\\]:")
    else()
        set(loaderEnv
            --unset=LD_LIBRARY_PATH
            LD_DEBUG=libs
        )
        set(loadPrefix "calling init:")
    endif()
    if(rendererHeadless)
        list(PREPEND loaderEnv --unset=DISPLAY --unset=WAYLAND_DISPLAY --unset=WAYLAND_SOCKET)
    endif()
    set(offline "${rendererProjectRunRoot}/OfflineBuild")
    set(offlineProducer "${rendererProjectRunRoot}/OfflineEngineBuild")
    file(RENAME "${rendererProjectBuild}" "${offline}")
    file(RENAME "${rendererProducerBuild}" "${offlineProducer}")
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" -E env ${loaderEnv} ${ARGN}
        WORKING_DIRECTORY "${deploy}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE stdout
        ERROR_VARIABLE stderr
        TIMEOUT 75
    )
    file(RENAME "${offlineProducer}" "${rendererProducerBuild}")
    file(RENAME "${offline}" "${rendererProjectBuild}")
    file(WRITE "${rendererProjectRunRoot}/deployment.log" "${stdout}\n${stderr}")
    if(PANGU_LINK_MODE STREQUAL "Modular")
        file(REAL_PATH "${deploy}" deployPath)
        string(
            REGEX MATCHALL "${loadPrefix}[^\r\n]*/libPangu[^/\r\n]*"
            libraries
            "${stdout}\n${stderr}"
        )
        if(NOT libraries MATCHES "lib${requiredModule}[.]")
            message(FATAL_ERROR "Missing ${requiredModule} in ${rendererProjectRunRoot}/deployment.log")
        endif()
        foreach(line IN LISTS libraries)
            string(
                FIND "${line}"
                "${deployPath}/libPangu"
                localPath
            )
            if(localPath EQUAL -1)
                message(FATAL_ERROR "Pangu library loaded outside deployment: ${line}")
            endif()
        endforeach()
    endif()
    set(exitCode "${result}" PARENT_SCOPE)
    set(output "${stdout}" PARENT_SCOPE)
    set(errors "${stderr}" PARENT_SCOPE)
endfunction()
