_pangu_prepare_integration_game_module("${external}" FixtureGameB FixtureGameRetired Retired 0xc3)
file(APPEND "${external}/Source/FixtureGameRetired/FixtureGameRetiredModule.cpp" [=[

extern "C" __declspec(dllimport) int Adapter();
const int kAdapterVersion = Adapter();
]=])
file(READ "${external}/Project.toml" finalManifest)
string(REPLACE "game = 'FixtureGameB'" "game = 'FixtureGameRetired'" previousManifest "${finalManifest}")
file(WRITE "${external}/Project.toml" "${previousManifest}")
_pangu_build_windows_game("${external}" FixtureGameBDeployGame)
_pangu_run_project_command(PASS "" ${gameReuseObserver} "${projectBinary}" "${externalActions}" "${projectBinary}")
if(NOT EXISTS "${package}/PanguGame-FixtureGameRetired.dll")
    message(FATAL_ERROR "Missing first business module before package update")
endif()
file(WRITE "${package}/user.txt" "preserve")
file(WRITE "${external}/Project.toml" "${finalManifest}")
if(NOT checkWindowsGameReuse)
    _pangu_change_windows_game_shader()
endif()
_pangu_build_windows_game("${external}" FixtureGameBDeployGame)
_pangu_run_project_command(PASS "" ${gameReuseObserver} "${projectBinary}" "${externalActions}" "${projectBinary}")
file(READ "${package}/Project.run.json" manifest)
_pangu_reject_test_text("${manifest}" "${PANGU_TEST_ROOT}")
_pangu_reject_test_text("${manifest}" "FixtureEditor")
foreach(
    file
    IN
    ITEMS
        PanguGame-FixtureGameB.dll
        FixtureEnginePhysics.dll
        FixtureGameBackend.dll
        FixtureBridge.dll
        FixtureLeaf.dll
        FixtureAdapter.dll
        PanguRenderer.dll
        PanguApplication.dll
        D3D12/D3D12Core.dll
        "${shader}"
)
    if(NOT EXISTS "${package}/${file}")
        message(FATAL_ERROR "Missing packaged dependency: ${file}")
    endif()
endforeach()
if(EXISTS "${package}/PanguEditor-FixtureEditor.dll" OR EXISTS "${package}/PanguGame-FixtureGameRetired.dll")
    message(FATAL_ERROR "Package contains another project or editor module")
endif()

file(READ "${package}/user.txt" userContent)
if(NOT userContent STREQUAL "preserve")
    message(FATAL_ERROR "Package update changed user-owned content")
endif()
set(nativePackage "${originBinary}/Deploy")
if(NOT EXISTS "${nativePackage}/PanguGame-FixtureGameA.dll" OR EXISTS "${nativePackage}/PanguGame-FixtureGameB.dll")
    message(FATAL_ERROR "The native package lost its independent business module")
endif()
file(RENAME "${nativePackage}" "${unitRoot}/Package-Native")
