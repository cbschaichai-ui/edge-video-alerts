cmake_minimum_required(VERSION 3.22)

project(edge_video VERSION 0.1.0 LANGUAGES CXX)

# 本项目所有 C++ 目标使用相同的语言标准和警告选项。
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
add_compile_options(-Wall -Wextra -Wpedantic)

option(EDGE_VIDEO_ENABLE_TENSORRT
    "Build TensorRT inference and applications"
    OFF
)

option(EDGE_VIDEO_ENABLE_HTTP
    "Build HTTP event query service"
    OFF
)

option(EDGE_VIDEO_ENABLE_V4L2
    "Build FFmpeg V4L2 camera input support"
    OFF
)

option(EDGE_VIDEO_ENABLE_CSI
    "Build GStreamer CSI camera input support"
    OFF
)

# 第三方依赖。接口目标集中传递 OpenCV 的头文件和链接信息。
find_package(OpenCV 4 REQUIRED COMPONENTS
    core imgproc imgcodecs videoio video
)
find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
    libavformat
    libavcodec
    libavutil
    libswscale
)

pkg_check_modules(SQLITE3 REQUIRED IMPORTED_TARGET sqlite3)

add_library(edge_opencv INTERFACE)
target_include_directories(edge_opencv SYSTEM INTERFACE ${OpenCV_INCLUDE_DIRS})
target_link_libraries(edge_opencv INTERFACE ${OpenCV_LIBS})

# 每个内部模块生成静态库，并向使用者提供项目公共头文件目录。
function(edge_add_module name)
    add_library(${name} STATIC ${ARGN})
    target_include_directories(${name} PUBLIC "${PROJECT_SOURCE_DIR}/include")
endfunction()

# 通用模块：主机与 Jetson 都可构建。
edge_add_module(edge_video_io
    src/video/ffmpeg_reader.cpp
    src/video/ffmpeg_resources.cpp
    src/video/frame_converter.cpp
    src/video/usb_frame_capture.cpp
)
target_link_libraries(edge_video_io
    PUBLIC PkgConfig::FFMPEG edge_opencv
    PRIVATE Threads::Threads
)

if(EDGE_VIDEO_ENABLE_V4L2)
    pkg_check_modules(AVDEVICE REQUIRED IMPORTED_TARGET libavdevice)
    target_link_libraries(edge_video_io PRIVATE PkgConfig::AVDEVICE)
    target_compile_definitions(edge_video_io PRIVATE EDGE_VIDEO_WITH_V4L2)
endif()

if(EDGE_VIDEO_ENABLE_CSI)
    pkg_check_modules(GSTREAMER_CSI REQUIRED IMPORTED_TARGET
        gstreamer-1.0
        gstreamer-app-1.0
        gstreamer-video-1.0
    )
    target_sources(edge_video_io PRIVATE src/video/gstreamer_csi_reader.cpp)
    target_link_libraries(edge_video_io PRIVATE PkgConfig::GSTREAMER_CSI)
endif()

edge_add_module(edge_geometry
    src/inference/letterbox.cpp
)

edge_add_module(edge_preprocess
    src/inference/preprocess.cpp
)
target_link_libraries(edge_preprocess PUBLIC edge_geometry edge_opencv)

edge_add_module(edge_postprocess
    src/inference/yolov8_postprocess.cpp
)
target_link_libraries(edge_postprocess PUBLIC edge_geometry)

edge_add_module(edge_tracking
    src/tracking/person_tracker.cpp
    src/tracking/association_distance.cpp
)
target_link_libraries(edge_tracking PUBLIC edge_opencv)

edge_add_module(edge_events
    src/events/zone.cpp
    src/events/zone_presence.cpp
    src/events/zone_event_manager.cpp
)
target_link_libraries(edge_events PUBLIC edge_opencv)

edge_add_module(edge_visualization
    src/visualization/frame_annotation.cpp
)
target_link_libraries(edge_visualization PUBLIC edge_events edge_opencv)

edge_add_module(edge_recording
    src/recording/event_snapshot.cpp
    src/recording/event_clip_recorder.cpp
)
target_link_libraries(edge_recording PUBLIC edge_visualization PRIVATE Threads::Threads)

# 证据读取仅使用标准库，供 HTTP 使用，不引入绘图/写图依赖。
edge_add_module(edge_evidence_reader
    src/recording/snapshot_reader.cpp
)

edge_add_module(edge_storage
    src/storage/event_store.cpp
    src/storage/alert_description_queue.cpp
)
target_link_libraries(edge_storage
    PRIVATE PkgConfig::SQLITE3
)

edge_add_module(edge_runtime
    src/runtime/run_config.cpp
    src/runtime/stop_request.cpp
    src/runtime/zone_event_processor.cpp
)
target_link_libraries(edge_runtime
    PUBLIC edge_recording edge_events edge_storage
    PRIVATE Threads::Threads
)

add_executable(event_store_probe
    tools/storage/probe_event_store.cpp
)
target_link_libraries(event_store_probe PRIVATE edge_storage)

add_executable(edge_event_query
    src/event_query.cpp
)
target_link_libraries(edge_event_query PRIVATE edge_storage)

add_executable(edge_event_list
    src/event_list.cpp
)
target_link_libraries(edge_event_list PRIVATE edge_storage)

add_executable(edge_alert_list
    src/alert_list.cpp
)
target_link_libraries(edge_alert_list PRIVATE edge_storage)

add_executable(zone_test
    tests/unit/zone_test.cpp
)
target_link_libraries(zone_test PRIVATE edge_events)

add_executable(zone_event_manager_test
    tests/unit/zone_event_manager_test.cpp
)
target_link_libraries(zone_event_manager_test PRIVATE edge_events)

add_executable(zone_presence_test
    tests/unit/zone_presence_test.cpp
)
target_link_libraries(zone_presence_test PRIVATE edge_events)

add_executable(association_distance_test
    tests/unit/association_distance_test.cpp
)
target_link_libraries(association_distance_test PRIVATE edge_tracking)

add_executable(person_tracker_test
    tests/unit/person_tracker_test.cpp
)
target_link_libraries(person_tracker_test PRIVATE edge_tracking)

# 程序和工具只列入口文件，复用上面的模块。
add_executable(edge_video src/main.cpp)
target_link_libraries(edge_video PRIVATE
    edge_video_io
    edge_tracking
    edge_events
    edge_runtime
    edge_visualization
)

add_executable(edge_alert_description_worker src/runtime/alert_description_worker.cpp)
target_link_libraries(edge_alert_description_worker PRIVATE
    edge_runtime edge_storage edge_evidence_reader Threads::Threads
)

if(EDGE_VIDEO_ENABLE_CSI)
    target_sources(edge_video PRIVATE src/visualization/csi_preview_publisher.cpp)
    target_link_libraries(edge_video PRIVATE Threads::Threads)
    target_compile_definitions(edge_video PRIVATE EDGE_VIDEO_WITH_CSI)
endif()


add_executable(video_inspect tools/video/inspect_stream.cpp)
target_link_libraries(video_inspect PRIVATE edge_video_io)

add_executable(image_compare tools/video/compare_images.cpp)
target_link_libraries(image_compare PRIVATE edge_opencv)

add_executable(ffmpeg_reader_probe tools/video/probe_reader.cpp)
target_link_libraries(ffmpeg_reader_probe PRIVATE edge_video_io)

add_executable(letterbox_probe tools/model/probe_letterbox.cpp)
target_link_libraries(letterbox_probe PRIVATE edge_geometry)

add_executable(preprocess_probe tools/model/probe_preprocess.cpp)
target_link_libraries(preprocess_probe PRIVATE edge_preprocess)

add_executable(candidate_probe tools/model/probe_candidates.cpp)
target_link_libraries(candidate_probe PRIVATE edge_postprocess)

# 板端推理模块及入口：仅在显式开启 TensorRT 时查找 CUDA/TensorRT。
if(EDGE_VIDEO_ENABLE_TENSORRT)
    find_package(CUDAToolkit REQUIRED)
    find_path(TENSORRT_INCLUDE_DIR NAMES NvInferRuntime.h REQUIRED)
    find_library(TENSORRT_LIBRARY NAMES nvinfer REQUIRED)

    edge_add_module(edge_trt
        src/inference/trt_runner.cpp
        src/inference/trt_logger.cpp
        src/inference/cuda_buffer.cpp
        src/inference/cuda_stream.cpp
    )
    target_include_directories(edge_trt SYSTEM PUBLIC ${TENSORRT_INCLUDE_DIR})
    target_link_libraries(edge_trt PUBLIC ${TENSORRT_LIBRARY} CUDA::cudart)

    target_compile_definitions(edge_video PRIVATE EDGE_VIDEO_WITH_TENSORRT)

    target_link_libraries(edge_video PRIVATE
        edge_preprocess
        edge_trt
        edge_postprocess
    )

    add_executable(trt_engine_probe tools/model/probe_engine.cpp)
    target_link_libraries(trt_engine_probe PRIVATE edge_trt)

    add_executable(edge_image_detect src/image_detect.cpp)
    target_link_libraries(edge_image_detect PRIVATE
        edge_preprocess
        edge_trt
        edge_postprocess
    )
endif()

# HTTP服务独立开关，启用时才要求HTTP和JSON开发依赖。
if(EDGE_VIDEO_ENABLE_HTTP)
    pkg_check_modules(CPPHTTPLIB REQUIRED IMPORTED_TARGET cpp-httplib)
    find_package(nlohmann_json 3.10 REQUIRED)

    edge_add_module(edge_api
        src/api/event_routes.cpp
        src/api/snapshot_routes.cpp
        src/api/clip_routes.cpp
        src/api/alert_routes.cpp
        src/api/route_support.cpp
    )
    target_link_libraries(edge_api
        PUBLIC PkgConfig::CPPHTTPLIB
        PRIVATE edge_storage edge_evidence_reader nlohmann_json::nlohmann_json
    )

    add_executable(edge_event_api
        src/event_api.cpp
    )
    target_link_libraries(edge_event_api PRIVATE edge_api)
endif()
