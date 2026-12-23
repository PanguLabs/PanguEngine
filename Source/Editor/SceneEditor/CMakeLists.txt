cmake_minimum_required(VERSION 4.0)

add_subdirectory(Core)

if((WIN32 OR LINUX) AND (PANGU_LINK_MODE STREQUAL "Modular" OR (BUILD_TESTING AND PANGU_BUILD_ENGINE_TESTS)))
    pangu_require_game_application()
    pangu_add_owned_subdirectory(
        SOURCE_DIR "${PANGU_ENGINE_SOURCE_DIR}/Source/ThirdParty/ImGui"
        OWNER engine
        RELATIVE_BINARY_DIR Source/ThirdParty/ImGui
    )
    add_subdirectory(Frontend)
endif()
