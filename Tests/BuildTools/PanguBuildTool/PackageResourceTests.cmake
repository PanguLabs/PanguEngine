cmake_minimum_required(VERSION 4.0)
include("${PANGU_ENGINE_ROOT}/cmake/Testing/TestWorkDirectory.cmake")
_pangu_begin_test_run("${PANGU_TEST_ROOT}")

# 无资产策略的小项目使用正式 Package 和 Runtime 模板。
block()
    set(root "${PANGU_TEST_ROOT}/RawPackage")
    set(PANGU_PROJECT_OWNER_BUILD "${root}/Graph")
    set(PANGU_PROJECT_OWNER_SOURCE "${root}/Source")
    set(destination "${PANGU_PROJECT_OWNER_BUILD}/Deploy")
    set(state "${PANGU_PROJECT_OWNER_BUILD}/Generated/GameDeployment")
    set(ownedDirectory "${state}/Owned")
    set(packageManifest "${state}/ProjectRun.json")
    set(packageResourceTool "${PANGU_TOOL_EXE}")
    set(CMAKE_CURRENT_FUNCTION_LIST_DIR "${PANGU_ENGINE_ROOT}/cmake")
    set(PANGU_LINK_MODE Monolithic)
    set(packageOwner "${PANGU_PROJECT_OWNER_BUILD}")
    set(files "")
    set(graphicsFiles "")
    set(agilityFiles "")
    set(sharedRuntimeClosure "")
    set(rawOld "Assets/Art/old.txt")
    set(rawNew "Assets/ART/NEW.txt")
    set(rawInputs "Config/UI/menu.json\n")
    file(WRITE "${PANGU_PROJECT_OWNER_SOURCE}/Config/UI/menu.json" "{}\n")
    if(NOT IS_DIRECTORY "${PANGU_PROJECT_OWNER_SOURCE}/Config/ui")
        file(WRITE "${PANGU_PROJECT_OWNER_SOURCE}/Config/ui/theme.json" "[]\n")
        string(APPEND rawInputs "Config/ui/theme.json\n")
        set(caseSensitive ON)
    else()
        set(probeDestination "${root}/AliasedRawDestination")
        set(probe "${probeDestination}/Scratch")
        file(MAKE_DIRECTORY "${probeDestination}")
        file(WRITE "${root}/AliasedResources.txt" "Config/UI/menu.json\nConfig/ui/theme.json\n")
        file(WRITE "${root}/NoRawOwners.txt" "")
        execute_process(COMMAND "${PANGU_TOOL_EXE}" raw-resource-preflight --root "${probeDestination}"
            --outputs "${root}/AliasedResources.txt" --verified "${root}/NoRawOwners.txt"
            --retirements "${root}/RawRetirements.txt" --raw-probe "${probe}"
            RESULT_VARIABLE probeResult ERROR_VARIABLE probeError)
        file(GLOB createdMembers "${probeDestination}/*")
        if(probeResult EQUAL 0 OR NOT probeError MATCHES "Conflicting raw asset spelling" OR createdMembers)
            message(FATAL_ERROR "Raw alias preflight did not reject an actual conflict and clean its probe: ${probeError}")
        endif()
    endif()
    file(WRITE "${PANGU_PROJECT_OWNER_SOURCE}/${rawOld}" "old raw data")
    file(WRITE "${state}/Resources.txt" "${rawOld}\n${rawInputs}")
    file(WRITE "${packageOwner}/ProjectRun.json"
        [=[{"sourceRoot":".","shaders":[],"modules":[],"name":"old"}]=])
    file(REAL_PATH "${packageOwner}" physicalOwner)
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/StageRuntimeFiles.cmake.in" "${state}/Runtime.cmake" @ONLY)
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/DeployProjectGame.cmake.in" "${state}/Package.cmake" @ONLY)

    execute_process(COMMAND "${CMAKE_COMMAND}" -P "${state}/Package.cmake" COMMAND_ERROR_IS_FATAL ANY)
    if(caseSensitive)
        file(READ "${destination}/Config/UI/menu.json" menu)
        file(READ "${destination}/Config/ui/theme.json" theme)
        if(NOT menu STREQUAL "{}\n" OR NOT theme STREQUAL "[]\n")
            message(FATAL_ERROR "Raw package rejected distinct directory spellings on this filesystem")
        endif()
    endif()

    file(SHA256 "${destination}/ProjectRun.json" oldManifest)
    file(SHA256 "${ownedDirectory}/${rawOld}" oldRawRecord)
    file(RENAME "${PANGU_PROJECT_OWNER_SOURCE}/Assets/Art" "${PANGU_PROJECT_OWNER_SOURCE}/Assets/Renaming")
    file(RENAME "${PANGU_PROJECT_OWNER_SOURCE}/Assets/Renaming" "${PANGU_PROJECT_OWNER_SOURCE}/Assets/ART")
    file(RENAME "${PANGU_PROJECT_OWNER_SOURCE}/Assets/ART/old.txt" "${PANGU_PROJECT_OWNER_SOURCE}/${rawNew}")
    file(WRITE "${state}/Resources.txt" "${rawNew}\n${rawInputs}")
    file(WRITE "${packageOwner}/ProjectRun.json"
        [=[{"sourceRoot":".","shaders":[],"modules":[],"name":"new"}]=])

    if(CMAKE_HOST_WIN32 AND IS_DIRECTORY "${destination}/Assets/ART")
        execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PANGU_PACKAGE_TEST_LOCK=${destination}/${rawOld}"
            "PANGU_PACKAGE_TEST_SCRIPT=${state}/Package.cmake" "PANGU_PACKAGE_TEST_CMAKE=${CMAKE_COMMAND}"
            powershell.exe -NoProfile -NonInteractive -Command [=[
                $ErrorActionPreference = 'Stop'
                $locked = [System.IO.File]::Open($env:PANGU_PACKAGE_TEST_LOCK,
                    [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, [System.IO.FileShare]::ReadWrite)
                try {
                    & $env:PANGU_PACKAGE_TEST_CMAKE -P $env:PANGU_PACKAGE_TEST_SCRIPT
                    $result = $LASTEXITCODE
                } finally {
                    $locked.Dispose()
                }
                exit $result
            ]=] RESULT_VARIABLE status ERROR_VARIABLE error)
        file(READ "${destination}/${rawOld}" raw)
        file(SHA256 "${ownedDirectory}/${rawOld}" rawRecord)
        file(SHA256 "${destination}/ProjectRun.json" manifestDigest)
        if(status EQUAL 0 OR NOT error MATCHES "old[.]txt" OR NOT raw STREQUAL "old raw data" OR
            NOT rawRecord STREQUAL oldRawRecord OR NOT manifestDigest STREQUAL oldManifest OR
            EXISTS "${state}/RawRetireRollback")
            message(FATAL_ERROR "Package did not preserve the old raw assets and ownership on a locked member: ${error}")
        endif()
    endif()

    execute_process(COMMAND "${CMAKE_COMMAND}" -P "${state}/Package.cmake" COMMAND_ERROR_IS_FATAL ANY)
    file(GLOB_RECURSE rawMembers RELATIVE "${destination}" "${destination}/Assets/*")
    file(SHA256 "${destination}/ProjectRun.json" manifestDigest)
    if(NOT rawMembers STREQUAL rawNew OR manifestDigest STREQUAL oldManifest OR
        EXISTS "${state}/RawRetireRollback")
        message(FATAL_ERROR "Raw package failed to publish after releasing the lock")
    endif()
endblock()
