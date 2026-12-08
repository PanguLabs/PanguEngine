# 分别修改业务源码和项目 Shader，核对彼此与原生消费图的隔离。
set(monitored
    "${host}"
    "${binary}/Bin/PanguRenderer.dll"
    "${origin}/${layout}/Bin/PanguGame-FixtureGameA.dll"
    "${origin}/${layout}/${shader}"
)
function(_pangu_game_stamps output)
    set(stamps)
    foreach(file IN LISTS monitored)
        file(
            TIMESTAMP "${file}"
            stamp
            "%s%f"
        )
        if(NOT stamp)
            message(FATAL_ERROR "Missing native artifact: ${file}")
        endif()
        list(APPEND stamps "${stamp}")
    endforeach()
    set(${output} "${stamps}" PARENT_SCOPE)
endfunction()
_pangu_game_stamps(before)
_pangu_build_windows_game("${external}" FixtureGameBDeployGame)
_pangu_run_project_command(PASS "" ${gameReuseObserver} "${projectBinary}" "${externalActions}" "${projectBinary}")
# C++ 和 Shader 分别修改，既要看到本项目的内容变化，也要核对另一侧没有被重建。
file(
    TIMESTAMP "${external}/${layout}/${shader}"
    shaderStamp
    "%s%f"
)
string(
    REPLACE "DisplayName = \"FixtureGameB\""
    "DisplayName = \"GameChanged\""
    gameSource
    "${gameSource}"
)
file(WRITE "${gameFile}" "${gameSource}")
file(SHA256 "${package}/PanguGame-FixtureGameB.dll" oldDll)
_pangu_build_windows_game("${external}" FixtureGameBDeployGame)
file(SHA256 "${package}/PanguGame-FixtureGameB.dll" newDll)
_pangu_run_project_command(PASS "" ${gameReuseObserver} "${projectBinary}" "${externalActions}" "${projectBinary}")
file(
    TIMESTAMP "${external}/${layout}/${shader}"
    afterSource
    "%s%f"
)
if(oldDll STREQUAL newDll OR NOT afterSource STREQUAL shaderStamp)
    message(FATAL_ERROR "Game source change did not isolate module recompilation")
endif()
set(projectDll "${external}/${layout}/Bin/PanguGame-FixtureGameB.dll")
file(
    TIMESTAMP "${projectDll}"
    dllStamp
    "%s%f"
)
file(SHA256 "${package}/${shader}" oldShader)
_pangu_change_windows_game_shader()
_pangu_build_windows_game("${external}" FixtureGameBDeployGame)
file(SHA256 "${package}/${shader}" newShader)
_pangu_run_project_command(PASS "" ${gameReuseObserver} "${projectBinary}" "${externalActions}" "${projectBinary}")
file(
    TIMESTAMP "${projectDll}"
    afterShader
    "%s%f"
)
_pangu_game_stamps(after)
if(oldShader STREQUAL newShader OR NOT afterShader STREQUAL dllStamp OR NOT after STREQUAL before)
    message(FATAL_ERROR "Unexpected shared Game or shader rebuild")
endif()
