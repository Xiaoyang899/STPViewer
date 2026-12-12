option(STP_BUILD_TESTS "Build STP Viewer regression tests" ON)
include("${CMAKE_CURRENT_LIST_DIR}/stp_deps.cmake")
find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets OpenGLWidgets Test)
if(APPLE AND TARGET WrapOpenGL::WrapOpenGL)
    # Qt 6.8's finder adds legacy AGL even when absent from the current SDK.
    # The arm64 renderer uses Cocoa/OpenGL, never the removed Carbon AGL API.
    if(NOT EXISTS "${CMAKE_OSX_SYSROOT}/System/Library/Frameworks/AGL.framework")
        get_target_property(_stp_gl_links WrapOpenGL::WrapOpenGL INTERFACE_LINK_LIBRARIES)
        list(FILTER _stp_gl_links EXCLUDE REGEX "(AGL\\.framework|-framework AGL)")
        set_property(TARGET WrapOpenGL::WrapOpenGL PROPERTY INTERFACE_LINK_LIBRARIES "${_stp_gl_links}")
    endif()
endif()

add_library(stp_core STATIC
    src/stp/cad_document.cpp src/stp/bom_export.cpp src/stp/part_export.cpp src/stp/pmi.cpp
    src/stp/measurement.cpp src/stp/measurement_path.cpp src/stp/part_placement.cpp src/stp/assembly_export.cpp
    src/stp/color_edits.cpp src/stp/section_state.cpp
    src/stp/export_scene.cpp src/stp/html_export.cpp resources/html_viewer.qrc
    src/stp/drawing.cpp src/stp/drawing_dxf.cpp src/stp/drawing_projection.cpp
    src/stp/drawing_geometry.cpp src/stp/drawing_fast.cpp src/stp/drawing_job.cpp
    resources/drawing/drawing_templates.qrc)
set_target_properties(stp_core PROPERTIES AUTORCC ON)
target_include_directories(stp_core PUBLIC src src/stp "${OpenCASCADE_INCLUDE_DIR}")
target_link_libraries(stp_core PUBLIC Qt6::Core Qt6::Gui STP::xlsxwriter
    TKernel TKMath TKG2d TKG3d TKGeomBase TKBRep TKGeomAlgo TKTopAlgo TKPrim TKMesh
    TKShHealing TKBO TKBool TKHLR TKService TKV3d TKOpenGl TKCDF TKLCAF TKCAF TKVCAF TKXCAF TKXSBase TKDESTEP)
target_compile_features(stp_core PUBLIC cxx_std_17)
if(MSVC)
    target_compile_options(stp_core PUBLIC /utf-8)
    target_compile_definitions(stp_core PUBLIC NOMINMAX _USE_MATH_DEFINES)
endif()

add_library(stp_view STATIC
    src/stp/fullscreen_button.cpp src/stp/fullscreen_button.h
    src/stp/part_transform_panel.cpp src/stp/part_transform_panel.h
    src/stp/section_panel.cpp src/stp/section_panel.h
    src/stp/drawing_dialog.cpp
    src/stp/viewer_widget.cpp src/stp/viewer_widget.h
    src/stp/measurement_panel.cpp src/stp/measurement_panel.h
    src/stp/cad_job_queue.cpp src/stp/cad_job_queue.h
    src/app/widget_occ_view.cpp src/app/widget_occ_view_impl.cpp
    src/app/qtopengl_utils.cpp src/app/occt_window.cpp)
target_link_libraries(stp_view PUBLIC stp_core MayoCoreLib Qt6::Widgets Qt6::OpenGLWidgets)
target_include_directories(stp_view PRIVATE src "${CMAKE_BINARY_DIR}")
set_target_properties(stp_view PROPERTIES AUTOMOC ON)
add_executable(STPViewer MACOSX_BUNDLE WIN32
    src/stp/main.cpp src/stp/main_window.cpp src/stp/main_window.h
    src/stp/document_workspace.cpp src/stp/document_workspace.h)
target_link_libraries(STPViewer PRIVATE stp_view)
target_include_directories(STPViewer PRIVATE src "${CMAKE_BINARY_DIR}")
target_compile_definitions(STPViewer PRIVATE
    STP_OCCT_RESOURCE_DIR="${STP_DEPS_PREFIX}/share/opencascade/resources"
    STP_TRANSLATION_DIR="${CMAKE_SOURCE_DIR}/resources/translations")
set_target_properties(STPViewer PROPERTIES
    AUTOMOC ON
    MACOSX_BUNDLE_BUNDLE_NAME "STP Viewer"
    MACOSX_BUNDLE_GUI_IDENTIFIER "local.stpviewer.desktop"
    MACOSX_BUNDLE_BUNDLE_VERSION "1.2.00"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "1.2.00")
if(APPLE)
    set(_stp_icon_name "stpviewer-aeme-navy-gold.icns")
    set(_stp_app_icon "${CMAKE_CURRENT_BINARY_DIR}/${_stp_icon_name}")
    configure_file("${PROJECT_SOURCE_DIR}/images/stpviewer-aeme.icns" "${_stp_app_icon}" COPYONLY)
    set(_stp_dock_logo "${PROJECT_SOURCE_DIR}/images/stpviewer-aeme.png")
    set_source_files_properties("${_stp_app_icon}" "${_stp_dock_logo}" PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
    target_sources(STPViewer PRIVATE "${_stp_app_icon}" "${_stp_dock_logo}")
    target_sources(STPViewer PRIVATE resources/stp_grab_icons.qrc)
    set_target_properties(STPViewer PROPERTIES AUTORCC ON)
    set_target_properties(STPViewer PROPERTIES MACOSX_BUNDLE_ICON_FILE "${_stp_icon_name}")
    enable_language(OBJCXX)
    target_sources(STPViewer PRIVATE src/stp/mac_dock_icon.mm)
    target_sources(stp_view PRIVATE src/stp/mac_accessibility.mm src/stp/mac_accessibility.h src/stp/mac_fullscreen_observer.mm)
    target_link_libraries(stp_view PRIVATE Qt6::GuiPrivate "-framework AppKit")
    target_compile_definitions(STPViewer PRIVATE GL_SILENCE_DEPRECATION)
    target_compile_definitions(stp_view PRIVATE GL_SILENCE_DEPRECATION)
endif()
if(WIN32)
    enable_language(RC)
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/stp_version.rc" [=[
#include <winver.h>
1 VERSIONINFO
 FILEVERSION 1,2,0,0
 PRODUCTVERSION 1,2,0,0
 FILEFLAGSMASK 0x3fL
 FILEFLAGS 0x0L
 FILEOS VOS_NT_WINDOWS32
 FILETYPE VFT_APP
 FILESUBTYPE 0x0L
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904b0"
        BEGIN
            VALUE "FileDescription", "STP Viewer\0"
            VALUE "FileVersion", "1.2.00\0"
            VALUE "InternalName", "STPViewer\0"
            VALUE "OriginalFilename", "STPViewer.exe\0"
            VALUE "ProductName", "STP Viewer\0"
            VALUE "ProductVersion", "1.2.00\0"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x0409, 1200
    END
END
]=])
    target_sources(STPViewer PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/stp_version.rc")
    target_sources(STPViewer PRIVATE images/stpviewer-aeme.rc resources/stp_icon.qrc resources/stp_grab_icons.qrc)
    # MSVC rc.exe does not report the nested ICO as a Ninja dependency.
    set_property(SOURCE images/stpviewer-aeme.rc APPEND PROPERTY OBJECT_DEPENDS
        "${PROJECT_SOURCE_DIR}/images/stpviewer-aeme.ico")
    set_target_properties(STPViewer PROPERTIES AUTORCC ON)
    target_include_directories(STPViewer PRIVATE images)
endif()
if(STP_BUILD_TESTS)
    enable_testing()
    add_executable(stp_projection_tests tests/stp_projection_tests.cpp)
    target_link_libraries(stp_projection_tests PRIVATE stp_core)
    add_test(NAME stp_projection_tests COMMAND stp_projection_tests)
    add_executable(stp_drawing_job_tests tests/stp_drawing_job_tests.cpp)
    target_link_libraries(stp_drawing_job_tests PRIVATE stp_core)
    add_test(NAME stp_drawing_job_tests COMMAND stp_drawing_job_tests)
    set_tests_properties(stp_drawing_job_tests PROPERTIES TIMEOUT 15)
    add_executable(stp_export_scene_tests tests/stp_export_scene_tests.cpp)
    target_link_libraries(stp_export_scene_tests PRIVATE stp_core)
    add_test(NAME stp_export_scene_tests COMMAND stp_export_scene_tests)
    add_executable(stp_html_export_tests tests/stp_html_export_tests.cpp)
    target_link_libraries(stp_html_export_tests PRIVATE stp_core)
    add_test(NAME stp_html_export_tests COMMAND stp_html_export_tests)
    add_executable(stp_drawing_tests tests/stp_drawing_tests.cpp)
    target_link_libraries(stp_drawing_tests PRIVATE stp_view)
    add_test(NAME stp_drawing_tests COMMAND stp_drawing_tests)
    set_tests_properties(stp_drawing_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    add_executable(stp_main_color_tests EXCLUDE_FROM_ALL tests/stp_main_color_tests.cpp
        src/stp/main_window.cpp src/stp/main_window.h src/stp/document_workspace.cpp src/stp/document_workspace.h resources/stp_grab_icons.qrc)
    target_link_libraries(stp_main_color_tests PRIVATE stp_view Qt6::Test)
    target_include_directories(stp_main_color_tests PRIVATE src "${CMAKE_BINARY_DIR}")
    target_compile_definitions(stp_main_color_tests PRIVATE STP_OCCT_RESOURCE_DIR="${STP_DEPS_PREFIX}/share/opencascade/resources")
    set_target_properties(stp_main_color_tests PROPERTIES AUTOMOC ON AUTORCC ON)
    add_executable(stp_fullscreen_tests EXCLUDE_FROM_ALL tests/stp_fullscreen_tests.cpp
        src/stp/main_window.cpp src/stp/main_window.h src/stp/document_workspace.cpp src/stp/document_workspace.h resources/stp_grab_icons.qrc)
    target_link_libraries(stp_fullscreen_tests PRIVATE stp_view Qt6::Test)
    target_include_directories(stp_fullscreen_tests PRIVATE src "${CMAKE_BINARY_DIR}")
    target_compile_definitions(stp_fullscreen_tests PRIVATE STP_OCCT_RESOURCE_DIR="${STP_DEPS_PREFIX}/share/opencascade/resources")
    set_target_properties(stp_fullscreen_tests PROPERTIES AUTOMOC ON AUTORCC ON)

    add_executable(stp_bom_outline_tests tests/stp_bom_outline_tests.cpp)
    target_link_libraries(stp_bom_outline_tests PRIVATE stp_core ZLIB::ZLIB)
    add_test(NAME stp_bom_outline_tests COMMAND stp_bom_outline_tests)
    add_executable(stp_color_edit_integration_tests EXCLUDE_FROM_ALL tests/stp_color_edit_integration_tests.cpp)
    target_link_libraries(stp_color_edit_integration_tests PRIVATE stp_view Qt6::Test)
    target_compile_definitions(stp_color_edit_integration_tests PRIVATE STP_OCCT_RESOURCE_DIR="${STP_DEPS_PREFIX}/share/opencascade/resources")
    add_executable(stp_color_edit_tests tests/stp_color_edit_tests.cpp)
    target_link_libraries(stp_color_edit_tests PRIVATE stp_core)
    add_test(NAME stp_color_edit_tests COMMAND stp_color_edit_tests)
    add_executable(stp_section_color_tests tests/stp_section_color_tests.cpp)
    target_link_libraries(stp_section_color_tests PRIVATE stp_core)
    add_test(NAME stp_section_color_tests COMMAND stp_section_color_tests)
    add_executable(stp_section_color_integration_tests EXCLUDE_FROM_ALL
        tests/stp_section_color_integration_tests.cpp src/stp/main_window.cpp src/stp/main_window.h
        src/stp/document_workspace.cpp src/stp/document_workspace.h resources/stp_grab_icons.qrc)
    target_link_libraries(stp_section_color_integration_tests PRIVATE stp_view Qt6::Test)
    target_include_directories(stp_section_color_integration_tests PRIVATE src "${CMAKE_BINARY_DIR}")
    target_compile_definitions(stp_section_color_integration_tests PRIVATE STP_OCCT_RESOURCE_DIR="${STP_DEPS_PREFIX}/share/opencascade/resources")
    set_target_properties(stp_section_color_integration_tests PROPERTIES AUTOMOC ON AUTORCC ON)

    add_executable(stp_placement_tests tests/stp_placement_tests.cpp)
    target_link_libraries(stp_placement_tests PRIVATE stp_core)
    add_test(NAME stp_placement_tests COMMAND stp_placement_tests)
    add_executable(stp_transform_panel_tests tests/stp_transform_panel_tests.cpp)
    target_link_libraries(stp_transform_panel_tests PRIVATE stp_view)
    add_test(NAME stp_transform_panel_tests COMMAND stp_transform_panel_tests)
    set_tests_properties(stp_transform_panel_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    add_executable(stp_core_tests tests/stp_core_tests.cpp)
    target_link_libraries(stp_core_tests PRIVATE stp_core)
    add_test(NAME stp_core_tests COMMAND stp_core_tests)
    add_executable(stp_measurement_tests tests/stp_measurement_tests.cpp)
    target_link_libraries(stp_measurement_tests PRIVATE stp_core)
    add_test(NAME stp_measurement_tests COMMAND stp_measurement_tests)
    add_executable(stp_pmi_tests tests/stp_pmi_tests.cpp)
    target_link_libraries(stp_pmi_tests PRIVATE stp_core Qt6::Widgets)
    add_test(NAME stp_pmi_tests COMMAND stp_pmi_tests)
    set_tests_properties(stp_pmi_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    # Requires an interactive desktop and a working OpenGL driver. Build on demand;
    # headless CTest continues to exercise the CAD/data services independently.
    add_executable(stp_editing_integration_tests EXCLUDE_FROM_ALL
        tests/stp_editing_integration_tests.cpp src/stp/main_window.cpp src/stp/main_window.h
        src/stp/document_workspace.cpp src/stp/document_workspace.h)
    target_link_libraries(stp_editing_integration_tests PRIVATE stp_view Qt6::Test)
    target_include_directories(stp_editing_integration_tests PRIVATE src "${CMAKE_BINARY_DIR}")
    target_compile_definitions(stp_editing_integration_tests PRIVATE STP_OCCT_RESOURCE_DIR="${STP_DEPS_PREFIX}/share/opencascade/resources")
    set_target_properties(stp_editing_integration_tests PROPERTIES AUTOMOC ON)
    if(APPLE OR WIN32)
        target_sources(stp_editing_integration_tests PRIVATE resources/stp_grab_icons.qrc)
        set_target_properties(stp_editing_integration_tests PROPERTIES AUTORCC ON)
    endif()
    add_executable(stp_viewer_tests EXCLUDE_FROM_ALL tests/stp_viewer_tests.cpp)
    target_link_libraries(stp_viewer_tests PRIVATE stp_view Qt6::Test)
    target_compile_definitions(stp_viewer_tests PRIVATE
        STP_OCCT_RESOURCE_DIR="${STP_DEPS_PREFIX}/share/opencascade/resources")
    add_executable(stp_job_queue_tests tests/stp_job_queue_tests.cpp)
    target_link_libraries(stp_job_queue_tests PRIVATE stp_view)
    set_target_properties(stp_job_queue_tests PROPERTIES AUTOMOC ON)
    add_test(NAME stp_job_queue_tests COMMAND stp_job_queue_tests)
    add_executable(stp_model_export_ui_tests EXCLUDE_FROM_ALL tests/stp_model_export_ui_tests.cpp
        src/stp/document_workspace.cpp src/stp/document_workspace.h src/stp/main_window.cpp src/stp/main_window.h
        resources/stp_grab_icons.qrc)
    target_link_libraries(stp_model_export_ui_tests PRIVATE stp_view Qt6::Test)
    target_include_directories(stp_model_export_ui_tests PRIVATE src "${CMAKE_BINARY_DIR}")
    target_compile_definitions(stp_model_export_ui_tests PRIVATE STP_OCCT_RESOURCE_DIR="${STP_DEPS_PREFIX}/share/opencascade/resources")
    set_target_properties(stp_model_export_ui_tests PROPERTIES AUTOMOC ON AUTORCC ON)
    add_executable(stp_workspace_tests EXCLUDE_FROM_ALL
        tests/stp_workspace_tests.cpp src/stp/document_workspace.cpp src/stp/document_workspace.h
        src/stp/main_window.cpp src/stp/main_window.h)
    target_link_libraries(stp_workspace_tests PRIVATE stp_view Qt6::Test)
    target_include_directories(stp_workspace_tests PRIVATE src "${CMAKE_BINARY_DIR}")
    target_compile_definitions(stp_workspace_tests PRIVATE
        STP_OCCT_RESOURCE_DIR="${STP_DEPS_PREFIX}/share/opencascade/resources")
    set_target_properties(stp_workspace_tests PROPERTIES AUTOMOC ON)
    add_executable(stp_appearance_tests EXCLUDE_FROM_ALL
        tests/stp_appearance_tests.cpp src/stp/document_workspace.cpp src/stp/document_workspace.h
        src/stp/main_window.cpp src/stp/main_window.h)
    target_link_libraries(stp_appearance_tests PRIVATE stp_view Qt6::Test)
    target_include_directories(stp_appearance_tests PRIVATE src "${CMAKE_BINARY_DIR}")
    target_compile_definitions(stp_appearance_tests PRIVATE
        STP_OCCT_RESOURCE_DIR="${STP_DEPS_PREFIX}/share/opencascade/resources")
    set_target_properties(stp_appearance_tests PROPERTIES AUTOMOC ON)
    if(APPLE)
        set(_stp_layout_target stp_mac_layout_tests)
    else()
        set(_stp_layout_target stp_layout_tests)
    endif()
    add_executable(${_stp_layout_target} EXCLUDE_FROM_ALL
        tests/stp_mac_layout_tests.cpp src/stp/main_window.cpp src/stp/main_window.h)
    target_link_libraries(${_stp_layout_target} PRIVATE stp_view Qt6::Test)
    target_include_directories(${_stp_layout_target} PRIVATE src "${CMAKE_BINARY_DIR}")
    target_compile_definitions(${_stp_layout_target} PRIVATE
        STP_OCCT_RESOURCE_DIR="${STP_DEPS_PREFIX}/share/opencascade/resources")
    set_target_properties(${_stp_layout_target} PROPERTIES AUTOMOC ON)
    if(APPLE OR WIN32)
        foreach(_stp_grab_target stp_workspace_tests stp_appearance_tests ${_stp_layout_target})
            target_sources(${_stp_grab_target} PRIVATE resources/stp_grab_icons.qrc)
            set_target_properties(${_stp_grab_target} PROPERTIES AUTORCC ON)
        endforeach()
        if(APPLE)
            add_executable(stp_mac_accessibility_tests EXCLUDE_FROM_ALL tests/stp_mac_accessibility_tests.mm)
            target_link_libraries(stp_mac_accessibility_tests PRIVATE stp_view Qt6::Test Qt6::GuiPrivate "-framework AppKit")
        endif()
        add_executable(stp_measurement_integration_tests EXCLUDE_FROM_ALL
            tests/stp_measurement_integration_tests.cpp src/stp/document_workspace.cpp src/stp/document_workspace.h
            src/stp/main_window.cpp src/stp/main_window.h resources/stp_grab_icons.qrc)
        target_link_libraries(stp_measurement_integration_tests PRIVATE stp_view Qt6::Test)
        target_include_directories(stp_measurement_integration_tests PRIVATE src "${CMAKE_BINARY_DIR}")
        target_compile_definitions(stp_measurement_integration_tests PRIVATE
            STP_OCCT_RESOURCE_DIR="${STP_DEPS_PREFIX}/share/opencascade/resources")
        set_target_properties(stp_measurement_integration_tests PROPERTIES AUTOMOC ON AUTORCC ON)
    endif()
endif()
