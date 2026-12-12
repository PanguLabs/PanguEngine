set(fixtureSource "${PANGU_PROJECT_OWNER_SOURCE}")
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguApplication.cmake")

pangu_add_application(TARGET CheckContext KIND HEADLESS SOURCES "${fixtureSource}/CheckContext.cpp")
option(PANGU_RENDERER_TEST_GRAPHICS "Build the graphical consumer fixture" OFF)
if(PANGU_RENDERER_TEST_GRAPHICS)
    pangu_add_application(TARGET FirstFrame KIND GRAPHICS SOURCES "${fixtureSource}/FirstFrame.cpp")
    file(
        GENERATE OUTPUT "${CMAKE_BINARY_DIR}/FirstFrameArtifacts.cmake"
        CONTENT "set(executable [==[$<TARGET_FILE:FirstFrame>]==])\n"
    )
endif()
option(PANGU_RENDERER_TEST_TRIANGLE "Build the graphical triangle consumer fixture and its shaders" OFF)
option(PANGU_RENDERER_TEST_TRIANGLE_LINK "Build the graphical triangle consumer fixture for link verification" OFF)
option(PANGU_RENDERER_TEST_INDEXED_MESH "Select indexed geometry for the graphical draw fixture" OFF)
option(PANGU_RENDERER_TEST_MESH_TRANSFORM "Select the transformed indexed quad fixture" OFF)
option(PANGU_RENDERER_TEST_RETAINED_SCENE_LINK "Build the retained-scene link fixture" OFF)
if(PANGU_RENDERER_TEST_TRIANGLE OR PANGU_RENDERER_TEST_TRIANGLE_LINK)
    set(triangleShaderOption)
    if(PANGU_RENDERER_TEST_TRIANGLE)
        set(triangleShaderOption TRIANGLE_SHADERS)
    endif()
    set(drawTarget FirstTriangle)
    set(drawOption)
    if(PANGU_RENDERER_TEST_RETAINED_SCENE_LINK)
        set(drawTarget RetainedScene)
    elseif(PANGU_RENDERER_TEST_MESH_TRANSFORM)
        set(drawTarget MeshTransform)
        set(drawOption INDEXED_MESH)
        if(PANGU_RENDERER_TEST_TRIANGLE)
            set(triangleShaderOption MESH_TRANSFORM_SHADERS)
        endif()
    elseif(PANGU_RENDERER_TEST_INDEXED_MESH)
        set(drawTarget IndexedMesh)
        set(drawOption INDEXED_MESH)
    endif()
    pangu_add_application(
        TARGET ${drawTarget}
        KIND GRAPHICS
        ${drawOption}
        ${triangleShaderOption}
        SOURCES
            "${fixtureSource}/${drawTarget}.cpp"
    )
    file(
        GENERATE OUTPUT "${CMAKE_BINARY_DIR}/${drawTarget}Artifacts.cmake"
        CONTENT
            "set(executable [==[$<TARGET_FILE:${drawTarget}>]==])\nset(application [==[$<TARGET_FILE:Pangu::Application>]==])\n"
    )
endif()
file(
    GENERATE OUTPUT "${CMAKE_BINARY_DIR}/CheckContextArtifacts.cmake"
    CONTENT
        "set(executable [==[$<TARGET_FILE:CheckContext>]==])\nset(runtimeLibraries [==[$<TARGET_RUNTIME_DLLS:CheckContext>]==])\n"
)
