# 小项目使用正式 Package、Runtime 和编译资源 Stage 模板，不启动引擎构建。
block()
    set(root "${PANGU_TEST_ROOT}/RawPackage")
    set(PANGU_PROJECT_OWNER_BUILD "${root}/Graph")
    set(PANGU_PROJECT_OWNER_SOURCE "${root}/Source")
    set(destination "${PANGU_PROJECT_OWNER_BUILD}/Deploy")
    set(state "${PANGU_PROJECT_OWNER_BUILD}/Generated/GameDeployment")
    set(ownedDirectory "${state}/Owned")
    set(packageManifest "${state}/Project.run.json")
    set(compiledState "${PANGU_PROJECT_OWNER_BUILD}/Generated/AssetDeployment/Package")
    set(compiledRoot "${PANGU_PROJECT_OWNER_BUILD}/CompiledAssets")
    set(packageAssets "${compiledState}/Stage.cmake")
    set(packageResourceTool "${PANGU_TOOL_EXE}")
    set(assetTool "${PANGU_TOOL_EXE}")
    set(CMAKE_CURRENT_FUNCTION_LIST_DIR "${PANGU_ENGINE_ROOT}/cmake")
    set(PANGU_LINK_MODE Monolithic)
    set(packageOwner "${PANGU_PROJECT_OWNER_BUILD}")
    set(files "")
    set(graphicsFiles "")
    set(agilityFiles "")
    set(sharedRuntimeClosure "")
    set(rawOld "Assets/Art/old.txt")
    set(rawNew "Assets/ART/NEW.txt")
    set(compiledOld "Scenes/old.scene.recipe")
    set(compiledNew "Scenes/new.scene.recipe")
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
        execute_process(COMMAND "${PANGU_TOOL_EXE}" render-asset-preflight --root "${probeDestination}"
            --outputs "${root}/AliasedResources.txt" --verified "${root}/NoRawOwners.txt" --raw-probe "${probe}"
            RESULT_VARIABLE probeResult ERROR_VARIABLE probeError)
        file(GLOB createdMembers "${probeDestination}/*")
        if(probeResult EQUAL 0 OR NOT probeError MATCHES "Conflicting raw asset spelling" OR createdMembers)
            message(FATAL_ERROR "Raw alias preflight did not reject an actual conflict and clean its probe: ${probeError}")
        endif()
    endif()
    file(WRITE "${PANGU_PROJECT_OWNER_SOURCE}/${rawOld}" "old raw data")
    file(WRITE "${compiledRoot}/${compiledOld}" "${first}")
    file(WRITE "${state}/Resources.txt" "${rawOld}\n${rawInputs}")
    file(WRITE "${compiledState}/Outputs.txt" "${compiledOld}\n")
    file(WRITE "${packageOwner}/Project.run.json"
        [=[{"sourceRoot":".","shaders":[],"modules":[],"assetFiles":{"old":"Scenes/old.scene.recipe"}}]=])
    file(REAL_PATH "${packageOwner}" physicalOwner)
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/StageRuntimeFiles.cmake.in" "${state}/Runtime.cmake" @ONLY)
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/DeployProjectGame.cmake.in" "${state}/Package.cmake" @ONLY)
    block()
        set(state "${compiledState}")
        set(ownedDirectory "${state}/Owned")
        string(APPEND destination "/CompiledAssets")
        set(packageManifest "")
        set(label Package)
        configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/StageRuntimeFiles.cmake.in" "${state}/Copy.cmake" @ONLY)
        configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/StageRenderAssets.cmake.in" "${state}/Stage.cmake" @ONLY)
    endblock()

    execute_process(COMMAND "${CMAKE_COMMAND}" -P "${state}/Package.cmake" COMMAND_ERROR_IS_FATAL ANY)
    if(caseSensitive)
        file(READ "${destination}/Config/UI/menu.json" menu)
        file(READ "${destination}/Config/ui/theme.json" theme)
        if(NOT menu STREQUAL "{}\n" OR NOT theme STREQUAL "[]\n")
            message(FATAL_ERROR "Raw package rejected distinct directory spellings on this filesystem")
        endif()
    endif()

    file(SHA256 "${destination}/Project.run.json" oldManifest)
    file(SHA256 "${ownedDirectory}/${rawOld}" oldRawRecord)
    file(SHA256 "${destination}/CompiledAssets/${compiledOld}" oldCompiledDigest)
    file(RENAME "${PANGU_PROJECT_OWNER_SOURCE}/Assets/Art" "${PANGU_PROJECT_OWNER_SOURCE}/Assets/Renaming")
    file(RENAME "${PANGU_PROJECT_OWNER_SOURCE}/Assets/Renaming" "${PANGU_PROJECT_OWNER_SOURCE}/Assets/ART")
    file(RENAME "${PANGU_PROJECT_OWNER_SOURCE}/Assets/ART/old.txt" "${PANGU_PROJECT_OWNER_SOURCE}/${rawNew}")
    file(WRITE "${state}/Resources.txt" "${rawNew}\n${rawInputs}")
    file(WRITE "${compiledRoot}/${compiledNew}" "${first}")
    file(WRITE "${compiledState}/Outputs.txt" "${compiledNew}\n")
    file(WRITE "${packageOwner}/Project.run.json"
        [=[{"sourceRoot":".","shaders":[],"modules":[],"assetFiles":{"new":"Scenes/new.scene.recipe"}}]=])

    if(CMAKE_HOST_WIN32 AND IS_DIRECTORY "${destination}/Assets/ART")
        set(lockedMembers "${destination}/${rawOld}" "${destination}/CompiledAssets/${compiledOld}")
        set(expectedDiagnostics "old[.]txt" "Compiled asset deployment failed")
        foreach(lockedMember expectedDiagnostic IN ZIP_LISTS lockedMembers expectedDiagnostics)
            execute_process(COMMAND "${CMAKE_COMMAND}" -E env "PANGU_PACKAGE_TEST_LOCK=${lockedMember}"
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
            file(SHA256 "${destination}/Project.run.json" manifestDigest)
            file(SHA256 "${destination}/CompiledAssets/${compiledOld}" compiledDigest)
            if(status EQUAL 0 OR NOT error MATCHES "${expectedDiagnostic}" OR NOT raw STREQUAL "old raw data" OR
                NOT rawRecord STREQUAL oldRawRecord OR NOT manifestDigest STREQUAL oldManifest OR
                NOT compiledDigest STREQUAL oldCompiledDigest OR EXISTS "${destination}/CompiledAssets/${compiledNew}" OR
                EXISTS "${state}/RawRetireRollback")
                message(FATAL_ERROR "Package did not preserve the old raw assets and ownership on a locked member: ${error}")
            endif()
        endforeach()
    endif()

    execute_process(COMMAND "${CMAKE_COMMAND}" -P "${state}/Package.cmake" COMMAND_ERROR_IS_FATAL ANY)
    file(GLOB_RECURSE rawMembers RELATIVE "${destination}" "${destination}/Assets/*")
    file(SHA256 "${destination}/Project.run.json" manifestDigest)
    if(NOT rawMembers STREQUAL rawNew OR manifestDigest STREQUAL oldManifest OR
        NOT EXISTS "${destination}/CompiledAssets/${compiledNew}" OR EXISTS "${state}/RawRetireRollback")
        message(FATAL_ERROR "Raw and compiled assets did not migrate after releasing the lock")
    endif()
endblock()
