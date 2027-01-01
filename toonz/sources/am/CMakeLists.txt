cmake_minimum_required(VERSION 3.10)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(OT3DAnimationMaster LANGUAGES CXX)
    set(AM_STANDALONE ON)
else()
    set(AM_STANDALONE OFF)
endif()
add_library(otam STATIC
    ammodel.cpp ammodel.h amselection.h
    amgeneratedmodel.cpp amgeneratedmodel.h
    ampaintsurface.cpp ampaintsurface.h
    amdecalcoverage.cpp amdecalcoverage.h
    amframing.cpp amframing.h
    amorientation.cpp amorientation.h
    amnormals.cpp
    ammaterial.cpp ammaterial.h
    amaction.cpp amaction.h
    amsculpt.cpp amsculpt.h
    amsculptbrush.cpp amsculptbrush.h
    amchoreography.cpp amchoreography.h
    amproject.cpp amproject.h
    amtopology.cpp amtopology.h
    ambones.cpp ambones.h
    amrigidview.cpp amrigidview.h
    amproxy.h
    flocking.cpp flocking.h
    amcage.cpp amcage.h
    amink.cpp amink.h
)
target_compile_features(otam PUBLIC cxx_std_17)
target_include_directories(otam PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(otam PROPERTIES POSITION_INDEPENDENT_CODE ON)
option(BUILD_AM_TESTS "Build native A:M parser/spatial regression tests" ${AM_STANDALONE})
if(BUILD_AM_TESTS)
    enable_testing()
    add_executable(amgeneratedmodel_test tests/amgeneratedmodel_test.cpp)
    target_link_libraries(amgeneratedmodel_test PRIVATE otam)
    target_compile_definitions(amgeneratedmodel_test PRIVATE
        PIPE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../../../doc/ot3d/samples/OT3D-Test-Pipe.mdl"
        SCULPT_PAD_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../../../doc/ot3d/samples/SculptPad.mdl")
    add_test(NAME amgeneratedmodel COMMAND amgeneratedmodel_test)
    add_executable(amselection_test tests/amselection_test.cpp)
    target_link_libraries(amselection_test PRIVATE otam)
    add_test(NAME amselection COMMAND amselection_test)
    add_executable(ampicking_test tests/ampicking_test.cpp)
    target_link_libraries(ampicking_test PRIVATE otam)
    add_test(NAME ampicking COMMAND ampicking_test)
    add_executable(orientation_test tests/orientation_test.cpp)
    target_link_libraries(orientation_test PRIVATE otam)
    add_test(NAME orientation COMMAND orientation_test)
    add_executable(ammodel_test tests/ammodel_test.cpp)
    target_link_libraries(ammodel_test PRIVATE otam)
    add_test(NAME ammodel COMMAND ammodel_test)
    add_executable(ampaintsurface_test tests/ampaintsurface_test.cpp)
    target_link_libraries(ampaintsurface_test PRIVATE otam)
    target_compile_definitions(ampaintsurface_test PRIVATE
        SCULPT_PAD_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../../../doc/ot3d/samples/SculptPad.mdl")
    add_test(NAME ampaintsurface COMMAND ampaintsurface_test)
    add_executable(amdecalcoverage_test tests/amdecalcoverage_test.cpp)
    target_link_libraries(amdecalcoverage_test PRIVATE otam)
    add_test(NAME amdecalcoverage COMMAND amdecalcoverage_test)
    add_executable(amflock_test tests/amflock_test.cpp)
    target_link_libraries(amflock_test PRIVATE otam)
    add_test(NAME amflock COMMAND amflock_test)
    add_executable(amframing_test tests/amframing_test.cpp)
    target_link_libraries(amframing_test PRIVATE otam)
    add_test(NAME amframing COMMAND amframing_test)
    add_executable(ammaterial_test tests/ammaterial_test.cpp)
    target_link_libraries(ammaterial_test PRIVATE otam)
    add_test(NAME ammaterial COMMAND ammaterial_test)
    add_executable(amaction_test tests/amaction_test.cpp)
    target_link_libraries(amaction_test PRIVATE otam)
    add_test(NAME amaction COMMAND amaction_test)
    add_executable(amsculpt_test tests/amsculpt_test.cpp)
    target_link_libraries(amsculpt_test PRIVATE otam)
    add_test(NAME amsculpt COMMAND amsculpt_test)
    add_executable(amsculptbrush_test tests/amsculptbrush_test.cpp)
    target_link_libraries(amsculptbrush_test PRIVATE otam)
    add_test(NAME amsculptbrush COMMAND amsculptbrush_test)
    add_executable(amtopology_test tests/amtopology_test.cpp)
    target_link_libraries(amtopology_test PRIVATE otam)
    target_compile_definitions(amtopology_test PRIVATE
        SCULPT_PAD_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../../../doc/ot3d/samples/SculptPad.mdl")
    add_test(NAME amtopology COMMAND amtopology_test)
    add_executable(amproject_test tests/amproject_test.cpp)
    target_link_libraries(amproject_test PRIVATE otam)
    add_test(NAME amproject COMMAND amproject_test)
    add_executable(amchoreography_test tests/amchoreography_test.cpp)
    target_link_libraries(amchoreography_test PRIVATE otam)
    add_test(NAME amchoreography COMMAND amchoreography_test)
    add_executable(amcage_test tests/amcage_test.cpp)
    target_link_libraries(amcage_test PRIVATE otam)
    add_test(NAME amcage COMMAND amcage_test)
    add_executable(am_inspect am_inspect.cpp)
    target_link_libraries(am_inspect PRIVATE otam)
endif()

if(BUILD_AM_LEVEL_TESTS AND NOT AM_STANDALONE)
    add_executable(amlevel_test tests/amlevel_test.cpp tests/ampaintdialog_test.cpp
        tests/ampaintstroke_test.cpp ../toonz/ampaintstroke.cpp
        ../toonz/ampaintcanvas.cpp ../toonz/ampaintdialog.cpp
        ../toonz/modelproxybake.cpp)
    target_link_libraries(amlevel_test PRIVATE
        toonzlib toonzqt otam Qt5::Core Qt5::Gui Qt5::Widgets
    )
    add_test(NAME amlevel COMMAND amlevel_test)
    ot_configure_native_test_runtime(amlevel)
    set_property(TEST amlevel APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

if(BUILD_AM_LEVEL_TESTS AND NOT AM_STANDALONE)
    add_executable(amfx_test tests/amfx_test.cpp ../toonz/liverendercontroller.cpp)
    # The test compiles the FX implementations directly into its executable.
    target_compile_definitions(amfx_test PRIVATE TNZSTDFX_EXPORTS)
    target_link_libraries(amfx_test PRIVATE toonzlib toonzqt Qt5::Widgets)
    add_test(NAME amfx COMMAND amfx_test)
    ot_configure_native_test_runtime(amfx)
    set_property(TEST amfx APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

if(BUILD_AM_LEVEL_TESTS AND NOT AM_STANDALONE)
    add_executable(amcamera_test tests/amcamera_test.cpp)
    target_compile_definitions(amcamera_test PRIVATE TNZSTDFX_EXPORTS)
    target_link_libraries(amcamera_test PRIVATE toonzlib toonzqt Qt5::Widgets)
    add_test(NAME amcamera COMMAND amcamera_test)
    ot_configure_native_test_runtime(amcamera)
    set_property(TEST amcamera APPEND PROPERTY ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
