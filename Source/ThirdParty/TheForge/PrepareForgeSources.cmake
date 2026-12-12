include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/../ApplyPatch.cmake")

function(_pangu_prepare_forge_config directory)
    pangu_apply_third_party_patch(
        SOURCE_DIR "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/Repo"
        RELATIVE_PATH Common_3/Application/Config.h
        PATCH_FILE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/Patch/0001-application-config.patch"
        INPUT_SHA256 79309c1a024ea1fb54d056ad5f392fe25ae61adb2e997d801a8f48deb6f9e1a0
        OUTPUT_SHA256 cfc00817f62a03d568edc01eb901ef11fc4103aab7f7fddd638abadbf8ac847d
        OUTPUT_FILE "${directory}/PanguForgeConfig.h"
    )
endfunction()
