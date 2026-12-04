cmake_minimum_required(VERSION 4.0)

if(NOT PANGU_SOURCE_ROOT OR NOT PANGU_TEST_ROOT)
    message(FATAL_ERROR "FindPackage tests require PANGU_SOURCE_ROOT and PANGU_TEST_ROOT")
endif()
string(RANDOM LENGTH 12 ALPHABET 0123456789abcdef runId)
set(root "${PANGU_TEST_ROOT}/${runId}/Package Discovery")
file(MAKE_DIRECTORY "${root}")
set(project
    [=[
cmake_minimum_required(VERSION 4.0)
if(SCENARIO STREQUAL "FormalEngine")
    project(PackageDiscovery LANGUAGES C CXX)
elseif(SCENARIO STREQUAL "MissingC")
    project(PackageDiscovery LANGUAGES CXX)
else()
    project(PackageDiscovery LANGUAGES NONE)
endif()
get_property(initialLanguages GLOBAL PROPERTY ENABLED_LANGUAGES)
set(BUILD_TESTING OFF)
list(PREPEND CMAKE_MODULE_PATH "@PANGU_SOURCE_ROOT@/cmake")
if(SCENARIO MATCHES "^Invalid")
    set(PANGU_ENGINE_SOURCE_DIR "${CMAKE_BINARY_DIR}/missing engine")
endif()
if(SCENARIO STREQUAL "Explicit")
    set(PANGU_ENGINE_SOURCE_DIR "@PANGU_SOURCE_ROOT@")
endif()
if(SCENARIO STREQUAL "InvalidQuiet")
    find_package(PanguEngine QUIET MODULE)
    if(PanguEngine_FOUND OR TARGET Pangu::Foundation OR COMMAND pangu_initialize)
        message(FATAL_ERROR "An invalid optional Engine must remain unavailable")
    endif()
    unset(PANGU_ENGINE_SOURCE_DIR)
endif()
find_package(PanguEngine REQUIRED MODULE)
find_package(PanguEngine REQUIRED MODULE)
file(REAL_PATH "@PANGU_SOURCE_ROOT@" expectedSource)
if(NOT PanguEngine_FOUND OR NOT COMMAND pangu_initialize OR
   NOT PANGU_ENGINE_SOURCE_DIR STREQUAL expectedSource)
    message(FATAL_ERROR "Package discovery did not expose the selected source Engine")
endif()
get_property(targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
get_property(languages GLOBAL PROPERTY ENABLED_LANGUAGES)
if(targets OR TARGET Pangu::Foundation OR TARGET ThirdParty::Flecs OR BUILD_TESTING OR
   NOT languages STREQUAL initialLanguages OR
   NOT CMAKE_PROJECT_NAME STREQUAL "PackageDiscovery" OR
   EXISTS "${CMAKE_BINARY_DIR}/Generated/BuildContext/CurrentProject.json" OR
   EXISTS "${CMAKE_BINARY_DIR}/BuildTools")
    message(FATAL_ERROR "Package discovery must not initialize or build the Engine")
endif()
if(SCENARIO STREQUAL "RelativeBuildRoot")
    set(PANGU_ENGINE_BUILD_ROOT relative)
    pangu_initialize()
elseif(SCENARIO STREQUAL "UnexpectedArgument")
    pangu_initialize("")
elseif(SCENARIO STREQUAL "MissingC")
    pangu_initialize()
elseif(SCENARIO STREQUAL "FormalEngine")
    include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguBuildLayout.cmake")
    set(PANGU_ENGINE_BUILD_ROOT "${CMAKE_BINARY_DIR}/Producer")
    pangu_claim_config_root(ROOT "${PANGU_ENGINE_BUILD_ROOT}" ROLE Engine SOURCE "${PANGU_ENGINE_SOURCE_DIR}")
    pangu_initialize()
endif()
]=]
)
string(CONFIGURE "${project}" project @ONLY)
file(WRITE "${root}/CMakeLists.txt" "${project}")

foreach(
    scenario
    IN
    ITEMS
        Implicit
        Explicit
        InvalidQuiet
        InvalidRequired
        RelativeBuildRoot
        UnexpectedArgument
        MissingC
        FormalEngine
)
    set(compilerArgs)
    if(scenario STREQUAL "MissingC" OR scenario STREQUAL "FormalEngine")
        set(compilerSuffix "")
        if(CMAKE_HOST_WIN32)
            set(compilerSuffix ".exe")
        endif()
        set(compilerArgs
            "-DCMAKE_CXX_COMPILER:FILEPATH=$ENV{LLVM_ROOT}/bin/clang++${compilerSuffix}"
            -DCMAKE_BUILD_TYPE=Release
        )
        if(scenario STREQUAL "FormalEngine")
            list(APPEND compilerArgs "-DCMAKE_C_COMPILER:FILEPATH=$ENV{LLVM_ROOT}/bin/clang${compilerSuffix}")
        endif()
    endif()
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" -S "${root}" -B "${root}/${scenario}" -G Ninja "-DSCENARIO=${scenario}" ${compilerArgs}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    file(WRITE "${root}/${scenario}.log" "exit=${result}\n${output}\n${error}")
    set(expectedDiagnostic "")
    if(scenario STREQUAL "InvalidRequired")
        set(expectedDiagnostic "Could NOT find PanguEngine")
    elseif(scenario STREQUAL "RelativeBuildRoot")
        set(expectedDiagnostic "Pangu Engine build root must be absolute")
    elseif(scenario STREQUAL "UnexpectedArgument")
        set(expectedDiagnostic "pangu_initialize takes no arguments")
    elseif(scenario STREQUAL "MissingC")
        set(expectedDiagnostic "pangu_initialize requires Project languages C and CXX")
    elseif(scenario STREQUAL "FormalEngine")
        set(expectedDiagnostic "exclusive embedded Engine root")
        if(EXISTS "${root}/${scenario}/Producer/Targets")
            message(FATAL_ERROR "Embedding touched the formal Engine target tree")
        endif()
    endif()
    if(expectedDiagnostic)
        string(
            FIND "${output}\n${error}"
            "${expectedDiagnostic}"
            found
        )
        if(result EQUAL 0 OR found LESS 0)
            message(FATAL_ERROR "${scenario}: expected failure '${expectedDiagnostic}':\n${output}\n${error}")
        endif()
    elseif(NOT result EQUAL 0)
        message(FATAL_ERROR "${scenario}: package discovery failed:\n${output}\n${error}")
    endif()
endforeach()
set(embedded "${root}/EmbeddedProject")
set(shared "${root}/ExclusiveEngine")
file(MAKE_DIRECTORY "${embedded}")
file(WRITE "${embedded}/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 4.0)
project(EmbeddedProject LANGUAGES C CXX)
list(PREPEND CMAKE_MODULE_PATH "${PANGU_ENGINE_SOURCE_DIR}/cmake")
find_package(PanguEngine REQUIRED MODULE)
pangu_initialize()
]=])
set(args -S "${embedded}" -G Ninja "-DPANGU_ENGINE_SOURCE_DIR=${PANGU_SOURCE_ROOT}"
    "-DPANGU_ENGINE_BUILD_ROOT=${shared}" "-DPANGU_META_HOST_BUILD_ROOT=${PANGU_META_HOST_BUILD_ROOT}"
    -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DPANGU_TARGET_KIND=Editor -DPANGU_LINK_MODE=Modular)
if(CMAKE_HOST_WIN32)
    list(APPEND args "-DCMAKE_C_COMPILER=$ENV{LLVM_ROOT}/bin/clang.exe" "-DCMAKE_CXX_COMPILER=$ENV{LLVM_ROOT}/bin/clang++.exe")
elseif(CMAKE_HOST_APPLE)
    list(APPEND args "-DCMAKE_TOOLCHAIN_FILE=${PANGU_SOURCE_ROOT}/cmake/Platform/macOS/Toolchain.cmake")
else()
    list(APPEND args "-DCMAKE_TOOLCHAIN_FILE=${PANGU_SOURCE_ROOT}/cmake/Platform/Linux/Toolchain.cmake")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" ${args} -B "${root}/First" COMMAND_ERROR_IS_FATAL ANY)
set(state "${shared}/Generated/BuildContext/CurrentProject.json")
file(SHA256 "${state}" original)
foreach(ownership IN ITEMS recorded legacy)
    if(ownership STREQUAL "legacy")
        file(REMOVE "${shared}/.pangu-embedded-owner")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" ${args} -B "${root}/Second"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error)
    file(SHA256 "${state}" actual)
    if(status EQUAL 0 OR NOT error MATCHES "embedded Engine root owner conflict" OR NOT actual STREQUAL original)
        message(FATAL_ERROR "Foreign embedded graph (${ownership}) accepted or changed BuildContext: ${output}\n${error}")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" ${args} -B "${root}/First" COMMAND_ERROR_IS_FATAL ANY)
    if(NOT EXISTS "${shared}/.pangu-embedded-owner")
        message(FATAL_ERROR "The original caller did not claim its embedded Engine root")
    endif()
endforeach()
message(STATUS "PanguEngine package discovery scenarios passed")
