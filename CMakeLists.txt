cmake_minimum_required(VERSION 3.30.5)

project(QStringClassV2 VERSION 0.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 REQUIRED COMPONENTS Quick)

qt_standard_project_setup(REQUIRES 6.10)

# Content of downloaded design from Figma to Qt or similar
# if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/importedcontent/CMakeLists.txt")
#     add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/importedcontent)
# endif()

qt_add_executable(appQStringClassV2
    main.cpp
)

qt_add_qml_module(appQStringClassV2
    URI QStringClassV2
    QML_FILES
    Main.qml
    SOURCES backend.h backend.cpp
)

# Qt for iOS sets MACOSX_BUNDLE_GUI_IDENTIFIER automatically since Qt 6.1.
# If you are developing for iOS or macOS you should consider setting an
# explicit, fixed bundle identifier manually though.
set_target_properties(appQStringClassV2 PROPERTIES
    #    MACOSX_BUNDLE_GUI_IDENTIFIER com.example.appQStringClassV2
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    MACOSX_BUNDLE TRUE
    WIN32_EXECUTABLE TRUE
)

target_link_libraries(appQStringClassV2
    PRIVATE Qt6::Quick
)

install(TARGETS appQStringClassV2
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
