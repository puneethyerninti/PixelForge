cmake_minimum_required(VERSION 3.21)

project(PixelForge
    VERSION 2.0.0
    DESCRIPTION "Offline cross-platform C++20, Qt 6, OpenCV & ONNX Runtime GPU/AI Image Studio"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(PIXELFORGE_BUILD_TESTS "Build PixelForge unit tests" ON)
option(PIXELFORGE_BUILD_CLI "Build PixelForge headless CLI tool" ON)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

# Find dependencies
find_package(OpenCV REQUIRED COMPONENTS core imgproc imgcodecs photo)
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Concurrent PrintSupport)

# Find ONNX Runtime (prefer DirectML GPU package on Windows, fallback to CPU/Linux)
set(ONNXRUNTIME_ROOT "" CACHE PATH "Path to ONNX Runtime root directory")
set(_ort_hints
    "${ONNXRUNTIME_ROOT}"
    "$ENV{ONNXRUNTIME_ROOT}"
    "D:/onnxruntime/onnxruntime-directml-1.24.4"
    "D:/onnxruntime/onnxruntime-win-x64-1.32.0"
    "/usr/local"
    "/usr"
)

find_path(ONNXRUNTIME_INCLUDE_DIR
    NAMES onnxruntime_cxx_api.h
    HINTS ${_ort_hints}
    PATH_SUFFIXES
        include
        include/onnxruntime
        include/onnxruntime/core/session
        build/native/include
    REQUIRED
)

find_library(ONNXRUNTIME_LIBRARY
    NAMES onnxruntime
    HINTS ${_ort_hints}
    PATH_SUFFIXES
        lib
        lib64
        runtimes/win-x64/native
        build/native/lib/x64
    REQUIRED
)

find_path(ONNXRUNTIME_DML_INCLUDE_DIR
    NAMES dml_provider_factory.h
    HINTS "${ONNXRUNTIME_INCLUDE_DIR}" ${_ort_hints}
    PATH_SUFFIXES include build/native/include
)

# ==============================================================================
# Core Image-Processing + Neural AI Library (UI-independent)
# ==============================================================================
add_library(PixelForgeCore STATIC
    src/core/Types.hpp
    src/core/Types.cpp
    src/core/MetadataInspector.hpp
    src/core/MetadataInspector.cpp
    src/core/DuplicateDetector.hpp
    src/core/DuplicateDetector.cpp
    src/core/AiEngine.hpp
    src/core/AiEngine.cpp
    src/core/ImageProcessor.hpp
    src/core/ImageProcessor.cpp
    src/core/BatchProcessor.hpp
    src/core/BatchProcessor.cpp
)

target_include_directories(PixelForgeCore
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${OpenCV_INCLUDE_DIRS}
        ${ONNXRUNTIME_INCLUDE_DIR}
)

target_link_libraries(PixelForgeCore
    PUBLIC
        ${OpenCV_LIBS}
        ${ONNXRUNTIME_LIBRARY}
)

if(ONNXRUNTIME_DML_INCLUDE_DIR)
    target_compile_definitions(PixelForgeCore PUBLIC PIXELFORGE_HAS_DIRECTML=1)
    message(STATUS "ONNX Runtime DirectML GPU acceleration enabled: ${ONNXRUNTIME_DML_INCLUDE_DIR}")
else()
    message(STATUS "ONNX Runtime DirectML headers not found; using CPU inference.")
endif()

if(MSVC)
    target_compile_options(PixelForgeCore PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(PixelForgeCore PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ==============================================================================
# Desktop Application (Qt 6 Widgets)
# ==============================================================================
set(PIXELFORGE_UI_SOURCES
    src/main.cpp
    src/ui/Theme.hpp
    src/ui/Theme.cpp
    src/ui/PresetManager.hpp
    src/ui/PresetManager.cpp
    src/ui/HistogramWidget.hpp
    src/ui/HistogramWidget.cpp
    src/ui/ToneCurveWidget.hpp
    src/ui/ToneCurveWidget.cpp
    src/ui/ComparisonPreviewWidget.hpp
    src/ui/ComparisonPreviewWidget.cpp
    src/ui/ImageWorkers.hpp
    src/ui/ImageWorkers.cpp
    src/ui/MainWindow.hpp
    src/ui/MainWindow.cpp
    assets/resources.qrc
)

if(WIN32)
    list(APPEND PIXELFORGE_UI_SOURCES assets/pixelforge.rc)
endif()

add_executable(PixelForge ${PIXELFORGE_UI_SOURCES})

target_include_directories(PixelForge
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(PixelForge
    PRIVATE
        PixelForgeCore
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Concurrent
        Qt6::PrintSupport
)

if(WIN32)
    set_target_properties(PixelForge PROPERTIES
        WIN32_EXECUTABLE ON
    )
endif()

if(ONNXRUNTIME_DML_INCLUDE_DIR)
    target_compile_definitions(PixelForgeCore PUBLIC PIXELFORGE_HAS_DIRECTML=1)
    message(STATUS "ONNX Runtime DirectML GPU acceleration enabled: ${ONNXRUNTIME_DML_INCLUDE_DIR}")
else()
    message(STATUS "ONNX Runtime DirectML headers not found; using CPU inference.")
endif()

if(MSVC)
    target_compile_options(PixelForge PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(PixelForge PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Copy ONNX Runtime DLLs and offline AI models alongside built binaries
if(WIN32)
    get_filename_component(_ort_lib_dir "${ONNXRUNTIME_LIBRARY}" DIRECTORY)
    if(EXISTS "${_ort_lib_dir}/onnxruntime.dll")
        add_custom_command(TARGET PixelForge POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_ort_lib_dir}/onnxruntime.dll"
                "$<TARGET_FILE_DIR:PixelForge>/onnxruntime.dll"
            COMMENT "Copying onnxruntime.dll..."
        )
    endif()
    if(EXISTS "${_ort_lib_dir}/onnxruntime_providers_shared.dll")
        add_custom_command(TARGET PixelForge POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${_ort_lib_dir}/onnxruntime_providers_shared.dll"
                "$<TARGET_FILE_DIR:PixelForge>/onnxruntime_providers_shared.dll"
            COMMENT "Copying onnxruntime_providers_shared.dll..."
        )
    endif()

    get_target_property(_qmake_exec Qt6::qmake IMPORTED_LOCATION)
    if(_qmake_exec)
        get_filename_component(_qt_bin_dir "${_qmake_exec}" DIRECTORY)
        find_program(WINDEPLOYQT_EXECUTABLE windeployqt HINTS "${_qt_bin_dir}")
        if(WINDEPLOYQT_EXECUTABLE)
            add_custom_command(TARGET PixelForge POST_BUILD
                COMMAND "${WINDEPLOYQT_EXECUTABLE}"
                        --no-translations
                        --no-system-d3d-compiler
                        --no-opengl-sw
                        "$<TARGET_FILE:PixelForge>"
                COMMENT "Deploying Qt runtime dependencies with windeployqt..."
            )
        endif()
    endif()
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/models")
    add_custom_command(TARGET PixelForge POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/models"
            "$<TARGET_FILE_DIR:PixelForge>/models"
        COMMENT "Copying offline AI ONNX models..."
    )
endif()

# ==============================================================================
# Headless Batch CLI
# ==============================================================================
if(PIXELFORGE_BUILD_CLI)
    add_executable(PixelForgeCLI
        src/cli/main.cpp
    )
    target_link_libraries(PixelForgeCLI
        PRIVATE
            PixelForgeCore
    )
    if(ONNXRUNTIME_DML_INCLUDE_DIR)
    target_compile_definitions(PixelForgeCore PUBLIC PIXELFORGE_HAS_DIRECTML=1)
    message(STATUS "ONNX Runtime DirectML GPU acceleration enabled: ${ONNXRUNTIME_DML_INCLUDE_DIR}")
else()
    message(STATUS "ONNX Runtime DirectML headers not found; using CPU inference.")
endif()

if(MSVC)
        target_compile_options(PixelForgeCLI PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(PixelForgeCLI PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()

# ==============================================================================
# Unit Tests
# ==============================================================================
if(PIXELFORGE_BUILD_TESTS)
    enable_testing()
    add_executable(PixelForgeTests
        tests/test_main.cpp
    )
    target_link_libraries(PixelForgeTests
        PRIVATE
            PixelForgeCore
    )
    target_compile_definitions(PixelForgeTests
        PRIVATE
            PIXELFORGE_MODELS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets/models"
    )
    if(ONNXRUNTIME_DML_INCLUDE_DIR)
    target_compile_definitions(PixelForgeCore PUBLIC PIXELFORGE_HAS_DIRECTML=1)
    message(STATUS "ONNX Runtime DirectML GPU acceleration enabled: ${ONNXRUNTIME_DML_INCLUDE_DIR}")
else()
    message(STATUS "ONNX Runtime DirectML headers not found; using CPU inference.")
endif()

if(MSVC)
        target_compile_options(PixelForgeTests PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(PixelForgeTests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME PixelForgeCoreTests COMMAND PixelForgeTests)
endif()

# ==============================================================================
# Install & CPack Release Packaging
# ==============================================================================
include(GNUInstallDirs)
install(TARGETS PixelForge
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
if(PIXELFORGE_BUILD_CLI)
    install(TARGETS PixelForgeCLI
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    )
endif()
install(DIRECTORY assets/models DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES README.md LICENSE CHANGELOG.md
    DESTINATION .
)

set(CPACK_PACKAGE_NAME "PixelForge-Pro")
set(CPACK_PACKAGE_VENDOR "PixelForge Studio")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_GENERATOR "ZIP")
include(CPack)
