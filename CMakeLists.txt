cmake_minimum_required(VERSION 4.1)
project(OAAY_Help)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

if (WIN32)
  if (MINGW)
    set(_QT_PREFIX "D:/QT/qtins/6.10.2/mingw_64")
  else()
    set(_QT_PREFIX "D:/QT/qtins/6.10.2/msvc2022_64")
  endif()
  set(CMAKE_PREFIX_PATH "${_QT_PREFIX}" CACHE PATH "Qt6 installation prefix" FORCE)
  set(Qt6_DIR "${_QT_PREFIX}/lib/cmake/Qt6" CACHE PATH "Qt6 package config directory" FORCE)
  set(Qt6Core_DIR "${_QT_PREFIX}/lib/cmake/Qt6Core" CACHE PATH "Qt6Core package config directory" FORCE)
  if (EXISTS "${_QT_PREFIX}/lib/cmake/Qt6CoreTools")
    set(Qt6CoreTools_DIR "${_QT_PREFIX}/lib/cmake/Qt6CoreTools" CACHE PATH "Qt6CoreTools package config directory" FORCE)
  endif()
  if (EXISTS "${_QT_PREFIX}/lib/cmake/Qt6EntryPointPrivate")
    set(Qt6EntryPointPrivate_DIR "${_QT_PREFIX}/lib/cmake/Qt6EntryPointPrivate" CACHE PATH "Qt6EntryPointPrivate package config directory" FORCE)
  endif()
endif()

find_package(Qt6 COMPONENTS
  Core
  Widgets
  Network
  REQUIRED)

add_executable(OAAY_Help
  main.cpp
  mainwindow.cpp
  mainwindow.h
  resources.qrc
  app_icon.rc
)
target_link_libraries(OAAY_Help
  Qt6::Core
  Qt6::Widgets
  Qt6::Network
)

if (WIN32 AND NOT DEFINED CMAKE_TOOLCHAIN_FILE)
    set(DEBUG_SUFFIX)
    if (MSVC AND CMAKE_BUILD_TYPE MATCHES "Debug")
        set(DEBUG_SUFFIX "d")
    endif()
    set(QT_INSTALL_PATH "${CMAKE_PREFIX_PATH}")
    if(NOT EXISTS "${QT_INSTALL_PATH}/bin")
        set(QT_INSTALL_PATH "${QT_INSTALL_PATH}/..")
        if(NOT EXISTS "${QT_INSTALL_PATH}/bin")
            set(QT_INSTALL_PATH "${QT_INSTALL_PATH}/..")
        endif()
    endif()
    if(EXISTS "${QT_INSTALL_PATH}/plugins/platforms/qwindows${DEBUG_SUFFIX}.dll")
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>/plugins/platforms/")
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy
                "${QT_INSTALL_PATH}/plugins/platforms/qwindows${DEBUG_SUFFIX}.dll"
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>/plugins/platforms/")
    endif()
    foreach(QT_LIB Core Gui Widgets Network )
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy
                "${QT_INSTALL_PATH}/bin/Qt6${QT_LIB}${DEBUG_SUFFIX}.dll"
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>")
    endforeach(QT_LIB)
endif()
