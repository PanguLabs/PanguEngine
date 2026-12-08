cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_HOST_WIN32)
    message(FATAL_ERROR "Windows Game acceptance requires a Windows host")
endif()
set(desktopTestName GameAcceptance)
set(checkWindowsGameReuse TRUE)
include("${CMAKE_CURRENT_LIST_DIR}/ProjectDeploymentTests.cmake")
