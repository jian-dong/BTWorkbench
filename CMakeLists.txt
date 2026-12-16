cmake_minimum_required(VERSION 3.20)
project(BehaviorTreeWorkbench VERSION 0.1.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(FetchContent)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Xml Svg Concurrent)
find_package(SQLite3 REQUIRED)

option(GROOT_ENABLE_MONITOR "Build the ZeroMQ monitor" ON)
option(BUILD_TESTING "Build the Workbench GoogleTest suite" ON)
if(GROOT_ENABLE_MONITOR)
    find_package(cppzmq REQUIRED)
endif()

set(GROOT_BTCPP_SOURCE_DIR "" CACHE PATH "Local source checkout of the pinned BehaviorTree.CPP revision")

# Check the actual build inputs, including local checkouts and cached downloads.
# From the pinned upstream checkout on Linux, reproduce the digest with
# find 3rdparty src include cmake CMakeLists.txt -type f | LC_ALL=C sort | xargs sha256sum | sha256sum
function(verify_btcpp_source root)
    file(GLOB_RECURSE inputs RELATIVE "${root}" CONFIGURE_DEPENDS
         "${root}/cmake/*" "${root}/3rdparty/*"
         "${root}/include/*" "${root}/src/*")
    list(APPEND inputs CMakeLists.txt)
    list(SORT inputs)
    set(manifest "")
    foreach(path IN LISTS inputs)
        file(SHA256 "${root}/${path}" digest)
        string(APPEND manifest "${digest}  ${path}\n")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${root}/${path}")
    endforeach()
    string(SHA256 actual "${manifest}")
    if(NOT actual STREQUAL "0dc6874fd7e42c7c0c3700b8f31b7be73c55d8a5ad9c16f0a0726087cfb4c52b")
        message(FATAL_ERROR "Expected unmodified BehaviorTree.CPP 4.11.2 at ${btcpp_revision}. "
                "Check the source checkout and build cache. Input digest: ${actual}")
    endif()
endfunction()

function(add_behavior_tree_dependency)
    set(btcpp_revision 4a4d1ca18c2fba690e950ec2ef0a883c49162346)
    set(BUILD_TESTING OFF)
    set(BTCPP_BUILD_TOOLS OFF)
    set(BTCPP_EXAMPLES OFF)
    set(BTCPP_SHARED_LIBS OFF)
    set(BTCPP_GROOT_INTERFACE ${GROOT_ENABLE_MONITOR})
    set(BTCPP_SQLITE_LOGGING ON)
    set(USE_V3_COMPATIBLE_NAMES OFF)
    set(USE_VENDORED_CPPZMQ OFF)
    set(CMAKE_AUTOMOC OFF)
    set(CMAKE_AUTOUIC OFF)
    set(CMAKE_AUTORCC OFF)

    if(GROOT_BTCPP_SOURCE_DIR)
        # Upstream generates .clangd in its source directory. Keep local checkouts untouched.
        set(source_dir "${CMAKE_BINARY_DIR}/btcpp-source-${btcpp_revision}")
        file(COPY "${GROOT_BTCPP_SOURCE_DIR}/" DESTINATION "${source_dir}"
             PATTERN ".git" EXCLUDE PATTERN "build" EXCLUDE)
    else()
        FetchContent_Declare(btcpp
            GIT_REPOSITORY https://github.com/BehaviorTree/BehaviorTree.CPP.git
            GIT_TAG ${btcpp_revision}
            GIT_CONFIG core.autocrlf=false
            SOURCE_SUBDIR _groot_handles_add_subdirectory)
        FetchContent_MakeAvailable(btcpp)
        set(source_dir "${btcpp_SOURCE_DIR}")
    endif()
    verify_btcpp_source("${source_dir}")
    add_subdirectory("${source_dir}" "${CMAKE_BINARY_DIR}/btcpp" EXCLUDE_FROM_ALL)
    get_directory_property(btcpp_version DIRECTORY "${source_dir}" DEFINITION PROJECT_VERSION)
    if(NOT btcpp_version STREQUAL "4.11.2")
        message(FATAL_ERROR "Workbench requires BehaviorTree.CPP 4.11.2. Found '${btcpp_version}'.")
    endif()
    set(workbench_btcpp_source "${source_dir}" PARENT_SCOPE)
endfunction()
add_behavior_tree_dependency()

add_subdirectory(QtNodeEditor)

add_library(behavior_tree_editor STATIC
    bt_editor/models/BehaviorTreeNodeModel.cpp
    bt_editor/models/SubtreeNodeModel.cpp
    bt_editor/mainwindow.cpp
    bt_editor/mainwindow_workspace.cpp
    bt_editor/workbench_theme.cpp
    bt_editor/tree_project.cpp
    bt_editor/editor_flowscene.cpp
    bt_editor/utils.cpp
    bt_editor/bt_editor_base.cpp
    bt_editor/debug_xml.cpp
    bt_editor/runtime_tree.cpp
    bt_editor/btlog_codec.cpp
    bt_editor/replay_log.cpp
    bt_editor/replay_timeline.cpp
    bt_editor/action_timeline.cpp
    bt_editor/graphic_container.cpp
    bt_editor/startup_dialog.cpp
    bt_editor/sidepanel_editor.cpp
    bt_editor/sidepanel_replay.cpp
    bt_editor/custom_node_dialog.cpp
    bt_editor/XML_utilities.cpp
)
target_include_directories(behavior_tree_editor PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(behavior_tree_editor PUBLIC QtNodeEditor BT::behaviortree_cpp)
target_link_libraries(behavior_tree_editor PRIVATE SQLite::SQLite3 Qt6::Concurrent)
if(GROOT_ENABLE_MONITOR)
    target_sources(behavior_tree_editor PRIVATE
        bt_editor/monitor_session.cpp bt_editor/ros_clock_capture.cpp
        bt_editor/sidepanel_monitor.cpp)
    target_compile_definitions(behavior_tree_editor PUBLIC ZMQ_FOUND)
    target_link_libraries(behavior_tree_editor PUBLIC cppzmq)
endif()

set(GROOT_APP_RESOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/bt_editor/resources/icons.qrc"
    "${CMAKE_CURRENT_SOURCE_DIR}/bt_editor/resources/style.qrc"
)
add_executable(Groot bt_editor/main.cpp ${GROOT_APP_RESOURCES} test_data/test_files.qrc)
set_target_properties(Groot PROPERTIES OUTPUT_NAME bt-workbench)
target_compile_definitions(Groot PRIVATE WORKBENCH_VERSION="${PROJECT_VERSION}")
target_link_libraries(Groot PRIVATE behavior_tree_editor)

if(BUILD_TESTING)
    add_subdirectory(test)
endif()

install(TARGETS Groot RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES bt-workbench.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES bt_editor/resources/svg/workbench.svg
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
    RENAME bt-workbench.svg)
install(FILES QtNodeEditor/LICENSE DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses
    RENAME QtNodeEditor-BSD-3-Clause.txt)
install(FILES licenses/FlatBuffers-Apache-2.0.txt
    DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses)
install(FILES LICENSE README.md ARCHITECTURE.md ROADMAP.md THIRD_PARTY_NOTICES.md
    DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(DIRECTORY docs/ DESTINATION ${CMAKE_INSTALL_DOCDIR}/docs
    FILES_MATCHING PATTERN "*.md")
install(FILES "${workbench_btcpp_source}/LICENSE"
    DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses RENAME BehaviorTree.CPP-MIT.txt)
install(FILES "${workbench_btcpp_source}/3rdparty/tinyxml2/LICENSE.txt"
    DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses RENAME TinyXML2-zlib.txt OPTIONAL)
install(FILES "${workbench_btcpp_source}/3rdparty/minitrace/LICENSE"
    DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses RENAME minitrace-MIT.txt OPTIONAL)
install(FILES "${workbench_btcpp_source}/3rdparty/minicoro/LICENSE"
    DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses RENAME minicoro-MIT.txt OPTIONAL)
if(GROOT_ENABLE_MONITOR)
    install(FILES "${workbench_btcpp_source}/3rdparty/cppzmq/LICENSE"
        DESTINATION ${CMAKE_INSTALL_DOCDIR}/licenses RENAME cppzmq-MIT.txt OPTIONAL)
endif()

set(CPACK_GENERATOR TGZ)
set(CPACK_PACKAGE_NAME bt-workbench)
set(CPACK_PACKAGE_FILE_NAME "${CPACK_PACKAGE_NAME}-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
set(CPACK_PACKAGE_CHECKSUM SHA256)
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
include(CPack)
