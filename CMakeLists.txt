cmake_minimum_required(VERSION 3.10)
project(FatParticleDetector LANGUAGES CXX CUDA)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

#Suppress deprecation warnings
if(MSVC)
    add_compile_options(/wd4996)
else()
    add_compile_options(-Wno-deprecated-declarations)
endif()

#Qt5
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt5 REQUIRED COMPONENTS Core Gui Widgets)

# Avoid Qt keyword macro collisions with other headers
add_definitions(-DQT_NO_KEYWORDS)

#OpenCV
find_package(OpenCV REQUIRED)

#CUDA & TensorRT
find_package(CUDA REQUIRED)

set(CUDA_DIR /usr/local/cuda-10.2)

include_directories(
    ${CUDA_INCLUDE_DIRS}
    ${CUDA_DIR}/include
    /usr/include/aarch64-linux-gnu       # TensorRT headers on Jetson
)

link_directories(
    ${CUDA_DIR}/targets/aarch64-linux/lib
)

#Sources
set(SOURCES
    src/main.cpp
    src/MainWindow.cpp
    src/CameraWorker.cpp
    src/VideoViewWidget.cpp
    src/VideoStageWidget.cpp
    src/BackendWorker.cpp
)

set(HEADERS
    include/MainWindow.h
    include/CameraWorker.h
    include/VideoViewWidget.h
    include/VideoStageWidget.h
    include/BackendWorker.h
)

include_directories(include)

add_executable(ParticleTrackerGUI ${SOURCES} ${HEADERS})

target_link_libraries(ParticleTrackerGUI
    Qt5::Core
    Qt5::Gui
    Qt5::Widgets
    ${OpenCV_LIBS}
    nvinfer
    nvinfer_plugin
    cuda
    cudart
)

set_property(TARGET ParticleTrackerGUI PROPERTY CXX_STANDARD 17)

#Copy engine file next to the binary after build
add_custom_command(TARGET ParticleTrackerGUI POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_SOURCE_DIR}/real_model_3.engine
        $<TARGET_FILE_DIR:ParticleTrackerGUI>/real_model_3.engine
)

#Copy resources folder next to the binary
add_custom_command(TARGET ParticleTrackerGUI POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_SOURCE_DIR}/resources
        $<TARGET_FILE_DIR:ParticleTrackerGUI>/resources
)
