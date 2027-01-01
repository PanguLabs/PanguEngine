cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/../SceneGraph/SceneProjectFixture.cmake")
set(project "${root}/Project")
set(fixture "${CMAKE_CURRENT_LIST_DIR}/Fixtures/InputProject")
file(COPY "${fixture}/Project.toml" "${fixture}/AssetStage.json" "${fixture}/Assets" DESTINATION "${project}")
pangu_stage_fixture("${tool}" "${project}" "${root}/Producer")
# 历史读取器也消费同一轮的字节。固定路径仅供独立的文件损坏对照。
file(COPY "${fixture}/Assets" DESTINATION "${root}")
file(COPY "${fixtureCompiled}/Input" DESTINATION "${root}/CompiledAssets")
