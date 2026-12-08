cmake_minimum_required(VERSION 4.0)
foreach(required IN ITEMS PG_SOURCE PG_BINARY PG_LLVM_ROOT PG_ENGINE)
    if(NOT IS_ABSOLUTE "${${required}}")
        message(FATAL_ERROR "Missing absolute prerequisite: ${required}")
    endif()
endforeach()
include("${PG_ENGINE}/cmake/Testing/TestWorkDirectory.cmake")
_pangu_begin_test_run("${PG_BINARY}")
if(NOT PG_CASE)
    set(PG_CASE Automatic)
endif()
set(suffix "")
if(CMAKE_HOST_WIN32)
    set(suffix .exe)
endif()
set(selectedRoot "${PG_LLVM_ROOT}")
set(engine "${PG_ENGINE}")
set(args)
set(expected "")
if(PG_CASE STREQUAL "RejectsLegacyIdentity")
    set(host "${PG_BINARY}/Host")
    file(MAKE_DIRECTORY "${host}")
    file(
        WRITE "${host}/PanguMetaTool.identity"
        "${PG_SOURCE}\n${PG_LLVM_ROOT}/bin/clang++${suffix}\n${PG_BINARY}/RetiredConfiguration.cmake\n"
    )
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" -E env "LLVM_ROOT=${PG_LLVM_ROOT}" "${CMAKE_COMMAND}"
            "-DPANGU_META_TOOL_SOURCE_DIR=${PG_SOURCE}" "-DPANGU_META_TOOL_BINARY_DIR=${host}"
            "-DPANGU_ENGINE_SOURCE_DIR=${PG_ENGINE}" -DPANGU_META_CONFIGURE_ONLY=ON -P
            "${PG_ENGINE}/cmake/BuildMetaTool.cmake"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    if(
        result
            EQUAL
            0
        OR NOT "${output}\n${error}"
            MATCHES
            "source/compiler/LLVM_ROOT changed"
        OR EXISTS
            "${host}/CMakeCache.txt"
    )
        message(FATAL_ERROR "Retired cache identity must be rejected without automatic migration:\n${output}\n${error}")
    endif()
    return()
endif()
if(PG_CASE STREQUAL "RejectsMissingRoot")
    set(selectedRoot "")
    set(expected "toolchain_error")
elseif(PG_CASE MATCHES "^(RejectsMissingDevelopmentPackage|RejectsMissingResource|ValidationFailureRetries)$")
    set(selectedRoot "${PG_BINARY}/LLVM")
    file(MAKE_DIRECTORY "${selectedRoot}/bin")
    foreach(name IN ITEMS clang clang++)
        set(link "${selectedRoot}/bin/${name}${suffix}")
        if(NOT EXISTS "${link}")
            file(
                CREATE_LINK
                    "${PG_LLVM_ROOT}/bin/${name}${suffix}"
                    "${link}"
                SYMBOLIC
                RESULT linked
            )
            if(NOT linked STREQUAL "0")
                message(FATAL_ERROR "Compiler alias fixture failed: ${linked}")
            endif()
        endif()
    endforeach()
    if(NOT PG_CASE STREQUAL "RejectsMissingDevelopmentPackage")
        foreach(package IN ITEMS llvm clang)
            if(package STREQUAL "llvm")
                set(config LLVMConfig.cmake)
            else()
                set(config ClangConfig.cmake)
            endif()
            file(MAKE_DIRECTORY "${selectedRoot}/lib/cmake/${package}")
            file(
                WRITE "${selectedRoot}/lib/cmake/${package}/${config}"
                "include([==[${PG_LLVM_ROOT}/lib/cmake/${package}/${config}]==])\n"
            )
        endforeach()
    endif()
    if(PG_CASE STREQUAL "ValidationFailureRetries")
        file(MAKE_DIRECTORY "${selectedRoot}/lib/clang/23/include")
        file(WRITE "${selectedRoot}/lib/clang/23/include/stddef.h" "")
    else()
        set(expected "toolchain_error")
    endif()
elseif(PG_CASE STREQUAL "RejectsWrongStdlib")
    if(CMAKE_HOST_WIN32)
        list(APPEND args "-DCMAKE_CXX_FLAGS:STRING=-D_ITERATOR_DEBUG_LEVEL=2 -D_DEBUG")
    elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND args "-DCMAKE_CXX_FLAGS:STRING=-stdlib=libc++")
    else()
        list(APPEND args "-DCMAKE_CXX_FLAGS:STRING=-stdlib=libstdc++")
    endif()
    set(expected "stdlib_mismatch")
elseif(PG_CASE MATCHES "^Rejects(MissingSources|WrongRevision)$")
    set(engine "${PG_BINARY}/Engine")
    set(adapter "${engine}/Source/ThirdParty/Zlib")
    file(MAKE_DIRECTORY "${adapter}")
    file(COPY "${PG_ENGINE}/Source/ThirdParty/Zlib/CMakeLists.txt" DESTINATION "${adapter}")
    set(expected "source missing")
    if(PG_CASE STREQUAL "RejectsWrongRevision")
        file(MAKE_DIRECTORY "${adapter}/Repo")
        file(WRITE "${adapter}/Repo/zlib.h" "/* 版本校验夹具 */\n")
        find_package(Git REQUIRED)
        execute_process(
            COMMAND
                "${GIT_EXECUTABLE}" init "${adapter}/Repo"
            COMMAND_ERROR_IS_FATAL ANY
            OUTPUT_QUIET
            ERROR_QUIET
        )
        execute_process(
            COMMAND
                "${GIT_EXECUTABLE}" -C "${adapter}/Repo" add zlib.h
            COMMAND_ERROR_IS_FATAL ANY
        )
        execute_process(
            COMMAND
                "${GIT_EXECUTABLE}" -C "${adapter}/Repo" -c user.name=DependencyFixture -c
                user.email=dependency-fixture@example.invalid -c commit.gpgsign=false "-c"
                "core.hooksPath=${PG_BINARY}/NoHooks" commit --allow-empty -m "测试：固定依赖版本"
            COMMAND_ERROR_IS_FATAL ANY
            OUTPUT_QUIET
            ERROR_QUIET
        )
        set(expected "revision mismatch")
    endif()
elseif(NOT PG_CASE STREQUAL "Automatic")
    message(FATAL_ERROR "Unknown discovery case: ${PG_CASE}")
endif()
execute_process(
    COMMAND
        "${CMAKE_COMMAND}" -E env "LLVM_ROOT=${selectedRoot}" --unset=VCPKG_ROOT --unset=CMAKE_TOOLCHAIN_FILE
        --unset=CMAKE_PREFIX_PATH "${CMAKE_COMMAND}" --fresh -S "${PG_SOURCE}" -B "${PG_BINARY}" -G Ninja
        -DBUILD_TESTING=OFF -DCMAKE_BUILD_TYPE=Release "-DPANGU_ENGINE_SOURCE_DIR=${engine}" ${args}
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
)
if(expected)
    if(result EQUAL 0 OR NOT "${output}\n${error}" MATCHES "${expected}")
        message(FATAL_ERROR "Expected ${expected}:\n${output}\n${error}")
    endif()
    return()
endif()
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Automatic LLVM discovery failed:\n${output}\n${error}")
endif()
set(tool "${PG_BINARY}/PanguMetaTool${suffix}")
if(PG_CASE STREQUAL "ValidationFailureRetries")
    file(WRITE "${selectedRoot}/lib/clang/23/include/stddef.h" "#error invalid_resource_fixture\n")
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" --build "${PG_BINARY}" --target PanguMetaTool --parallel 2
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    if(result EQUAL 0 OR NOT "${output}\n${error}" MATCHES "built tool validation failed" OR EXISTS "${tool}")
        message(FATAL_ERROR "Failed validation must fail the build and remove the executable:\n${output}\n${error}")
    endif()
    file(WRITE "${selectedRoot}/lib/clang/23/include/stddef.h" "")
endif()
foreach(pass RANGE 1 2)
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" --build "${PG_BINARY}" --target PanguMetaTool --parallel 2
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Ordinary tool build failed:\n${output}\n${error}")
    endif()
    if(pass EQUAL 2 AND NOT output MATCHES "no work to do")
        message(FATAL_ERROR "Unchanged ordinary tool build did work:\n${output}\n${error}")
    endif()
endforeach()
execute_process(
    COMMAND
        "${tool}" --check-clang
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Automatically discovered Clang check failed:\n${output}\n${error}")
endif()
if(EXISTS "${PG_BINARY}/Sdk" OR EXISTS "${PG_BINARY}/PanguMetaSdk.cmake" OR EXISTS "${PG_BINARY}/NativeDependencies")
    message(FATAL_ERROR "Ordinary tool build recreated the retired SDK layer")
endif()
