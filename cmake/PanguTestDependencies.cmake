include_guard(GLOBAL)

function(pangu_require_googletest)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "RTTI" "")
    if(arg_UNPARSED_ARGUMENTS OR arg_KEYWORDS_MISSING_VALUES OR NOT arg_RTTI MATCHES "^(ON|OFF)$")
        message(FATAL_ERROR "pangu_require_googletest requires RTTI ON|OFF")
    endif()
    if(arg_RTTI STREQUAL "OFF")
        message(FATAL_ERROR "RTTI OFF is not supported; use pangu_require_googletest(RTTI ON)")
    endif()
    set(root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/ThirdParty/GoogleTest")
    cmake_path(NORMAL_PATH root)
    set(revision "063de7e9578f82b369302001269680b4b1553359")
    foreach(
        source
        IN
        ITEMS
            googletest/src/gtest-all.cc
            googletest/src/gtest_main.cc
            googlemock/src/gmock-all.cc
            googlemock/src/gmock_main.cc
    )
        if(NOT EXISTS "${root}/Repo/${source}")
            message(FATAL_ERROR "GoogleTest source missing: ${root}/Repo/${source}; initialize the pinned submodule")
        endif()
    endforeach()
    find_package(Git REQUIRED QUIET)
    execute_process(
        COMMAND
            "${GIT_EXECUTABLE}" -C "${root}/Repo" rev-parse HEAD
        RESULT_VARIABLE result
        OUTPUT_VARIABLE actual
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_VARIABLE error
    )
    if(NOT result STREQUAL "0" OR NOT actual STREQUAL revision)
        message(FATAL_ERROR "GoogleTest revision conflict: expected ${revision}, got ${actual}: ${error}")
    endif()
    set(names
        gtest
        gtest_main
        gmock
        gmock_main
    )
    set(aliases
        GoogleTest
        GoogleTestMain
        GoogleMock
        GoogleMockMain
    )
    set(sources
        googletest/src/gtest-all.cc
        googletest/src/gtest_main.cc
        googlemock/src/gmock-all.cc
        googlemock/src/gmock_main.cc
    )
    set(existing OFF)
    foreach(name IN LISTS names)
        if(TARGET "${name}")
            set(existing ON)
        endif()
    endforeach()
    if(existing)
        # 不能仅信任父工程提供的版本字符串；同时核对来源、类型和实际编译契约。
        set(expectedOptions)
        if(CMAKE_SYSTEM_NAME STREQUAL "Windows" AND PANGU_TARGET_KIND STREQUAL "Game")
            get_property(expectedOptions DIRECTORY "${CMAKE_SOURCE_DIR}" PROPERTY PANGU_GAME_PREFIX_OPTIONS)
        endif()
        list(APPEND expectedOptions -fno-exceptions -frtti)
        foreach(index RANGE 0 3)
            list(GET names ${index} name)
            list(GET sources ${index} source)
            list(GET aliases ${index} alias)
            if(NOT TARGET "${name}")
                message(FATAL_ERROR "GoogleTest target conflict: incomplete target set (${name})")
            endif()
            get_target_property(kind "${name}" TYPE)
            get_target_property(targetRevision "${name}" PANGU_TEST_DEPENDENCY_REVISION)
            get_target_property(rtti "${name}" PANGU_TEST_RTTI)
            get_target_property(targetSources "${name}" SOURCES)
            get_target_property(options "${name}" COMPILE_OPTIONS)
            get_target_property(definitions "${name}" COMPILE_DEFINITIONS)
            get_target_property(interfaceDefinitions "${name}" INTERFACE_COMPILE_DEFINITIONS)
            get_target_property(features "${name}" INTERFACE_COMPILE_FEATURES)
            get_target_property(links "${name}" LINK_LIBRARIES)
            get_target_property(includes "${name}" INTERFACE_SYSTEM_INCLUDE_DIRECTORIES)
            if(NOT TARGET "ThirdParty::${alias}")
                message(FATAL_ERROR "GoogleTest target conflict: missing ThirdParty::${alias} alias")
            endif()
            get_target_property(actualTarget "ThirdParty::${alias}" ALIASED_TARGET)
            set(expectedLinks Threads::Threads)
            if(name STREQUAL "gtest_main" OR name STREQUAL "gmock")
                list(APPEND expectedLinks gtest)
            elseif(name STREQUAL "gmock_main")
                list(APPEND expectedLinks gmock)
            endif()
            if(
                NOT kind
                    STREQUAL
                    "STATIC_LIBRARY"
                OR NOT targetRevision
                    STREQUAL
                    revision
                OR NOT rtti
                    STREQUAL
                    arg_RTTI
                OR NOT targetSources
                    STREQUAL
                    "${root}/Repo/${source}"
                OR NOT options
                    STREQUAL
                    expectedOptions
                OR NOT definitions
                    STREQUAL
                    "GTEST_HAS_EXCEPTIONS=0;GTEST_HAS_RTTI=1"
                OR NOT interfaceDefinitions
                    STREQUAL
                    "GTEST_HAS_EXCEPTIONS=0;GTEST_HAS_RTTI=1"
                OR NOT "cxx_std_23"
                    IN_LIST
                    features
                OR NOT links
                    STREQUAL
                    expectedLinks
                OR NOT actualTarget
                    STREQUAL
                    name
                OR NOT "${root}/Repo/googletest/include"
                    IN_LIST
                    includes
                OR NOT "${root}/Repo/googlemock/include"
                    IN_LIST
                    includes
            )
                message(
                    FATAL_ERROR
                    "GoogleTest target conflict: incompatible ${name} source, revision or compile contract"
                )
            endif()
        endforeach()
        return()
    endif()
    set(PANGU_GOOGLETEST_RTTI "${arg_RTTI}")
    if(COMMAND pangu_add_owned_subdirectory AND PANGU_SOURCE_OWNER)
        pangu_add_owned_subdirectory(
            SOURCE_DIR "${root}"
            OWNER "${PANGU_SOURCE_OWNER}"
            RELATIVE_BINARY_DIR Source/ThirdParty/GoogleTest
            EXCLUDE_FROM_ALL
        )
    else()
        add_subdirectory("${root}" "${CMAKE_BINARY_DIR}/ThirdParty/GoogleTest" EXCLUDE_FROM_ALL)
    endif()
endfunction()

function(pangu_require_googlebenchmark)
    if(ARGC)
        message(FATAL_ERROR "pangu_require_googlebenchmark takes no arguments")
    endif()
    set(root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/ThirdParty/GoogleBenchmark")
    cmake_path(NORMAL_PATH root)
    set(revision "a6b4a9f00b36c19af9997d68a1cf6e0b5b3d032c")
    if(NOT EXISTS "${root}/Repo/CMakeLists.txt")
        message(FATAL_ERROR "Google Benchmark source missing: ${root}/Repo; initialize the pinned submodule")
    endif()
    find_package(Git REQUIRED QUIET)
    execute_process(
        COMMAND
            "${GIT_EXECUTABLE}" -C "${root}/Repo" rev-parse HEAD
        RESULT_VARIABLE result
        OUTPUT_VARIABLE actual
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_VARIABLE error
    )
    if(NOT result STREQUAL "0" OR NOT actual STREQUAL revision)
        message(FATAL_ERROR "Google Benchmark revision conflict: expected ${revision}, got ${actual}: ${error}")
    endif()
    get_property(created GLOBAL PROPERTY PANGU_GOOGLEBENCHMARK_CREATED)
    if(created)
        foreach(name IN ITEMS benchmark benchmark_main)
            string(TOUPPER "${name}" nameKey)
            foreach(
                prop
                IN
                ITEMS
                    TYPE
                    SOURCE_DIR
                    SOURCES
                    COMPILE_OPTIONS
                    COMPILE_DEFINITIONS
                    INTERFACE_COMPILE_FEATURES
                    LINK_LIBRARIES
            )
                get_target_property(value ${name} ${prop})
                get_property(expected GLOBAL PROPERTY "PANGU_GOOGLEBENCHMARK_${nameKey}_${prop}")
                if(NOT "${value}" STREQUAL "${expected}")
                    message(FATAL_ERROR "Google Benchmark target conflict: ${name} ${prop} changed")
                endif()
            endforeach()
        endforeach()
        return()
    endif()
    if(
        TARGET
            benchmark
        OR TARGET
            benchmark_main
        OR TARGET
            ThirdParty::GoogleBenchmark
        OR TARGET
            ThirdParty::GoogleBenchmarkMain
    )
        message(FATAL_ERROR "Google Benchmark target conflict: existing targets cannot be verified")
    endif()
    if(COMMAND pangu_add_owned_subdirectory AND PANGU_SOURCE_OWNER)
        pangu_add_owned_subdirectory(
            SOURCE_DIR "${root}"
            OWNER "${PANGU_SOURCE_OWNER}"
            RELATIVE_BINARY_DIR Source/ThirdParty/GoogleBenchmark
            EXCLUDE_FROM_ALL
        )
    else()
        add_subdirectory("${root}" "${CMAKE_BINARY_DIR}/ThirdParty/GoogleBenchmark" EXCLUDE_FROM_ALL)
    endif()
    foreach(name IN ITEMS benchmark benchmark_main)
        string(TOUPPER "${name}" nameKey)
        foreach(
            prop
            IN
            ITEMS
                TYPE
                SOURCE_DIR
                SOURCES
                COMPILE_OPTIONS
                COMPILE_DEFINITIONS
                INTERFACE_COMPILE_FEATURES
                LINK_LIBRARIES
        )
            get_target_property(value ${name} ${prop})
            set_property(
                GLOBAL
                PROPERTY
                    "PANGU_GOOGLEBENCHMARK_${nameKey}_${prop}"
                        "${value}"
            )
        endforeach()
    endforeach()
    set_property(
        GLOBAL
        PROPERTY
            PANGU_GOOGLEBENCHMARK_CREATED
                TRUE
    )
endfunction()
