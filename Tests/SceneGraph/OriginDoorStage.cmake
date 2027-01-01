cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/SceneProjectFixture.cmake")
if(DEFINED receipt)
    pangu_verify_fixture_stage("${project}" "${receipt}")
else()
    pangu_stage_fixture("${tool}" "${project}" "${output}/Producer")
endif()
# 只向无窗口轨迹测试提供本轮已核验的选定块。
foreach(member IN ITEMS Scenes/00000000000000000000000000001000.scene.recipe
        Input/00000000000000000000000000003000.input.recipe Input/Index.json)
    configure_file("${fixtureCompiled}/${member}" "${output}/${member}" COPYONLY)
endforeach()
