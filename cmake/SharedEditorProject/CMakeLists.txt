cmake_minimum_required(VERSION 4.0)
include("../ValidateBuildEnvironment.cmake")
project(
    PanguEditorProject
    LANGUAGES
        C
        CXX
)
set(expectedKind Editor)
include("../PanguImportSharedHost.cmake")
