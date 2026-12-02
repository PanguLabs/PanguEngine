cmake_minimum_required(VERSION 4.0)
include("../ValidateBuildEnvironment.cmake")
project(
    PanguGameProject
    LANGUAGES
        C
        CXX
)
set(expectedKind Game)
include("../PanguImportSharedHost.cmake")
