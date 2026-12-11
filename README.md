# Edge Video Alerts

基于 C++17 和 CMake 的视频区域告警系统，面向 Jetson。视频文件、USB 和 CSI 输入共用检测、跟踪及区域事件链路。程序为人员轨迹分配 ID，记录进入、停留达标和离开等状态，保存抓拍，并通过 SQLite、HTTP API 和网页提供告警查询。支持的摄像头路径还可以保存事件录像。

## 构建与读取视频

基础依赖为 C++17 编译器、CMake 3.22 或更新版本、pkg-config、OpenCV 4、FFmpeg 开发库和 SQLite3 开发库。

```bash
cmake -S . -B build/host
cmake --build build/host --parallel
```

把自己的视频放到 `data/raw/input.mp4`，或修改 `configs/examples/reader_run.yml` 中的 `video_path`。配置中的相对路径以配置文件所在目录解析。

```bash
./build/host/edge_video --config configs/examples/reader_run.yml --run-id local_demo_01
./build/host/zone_presence_test
./build/host/zone_event_manager_test
```

每次运行使用新的 `run_id`。样例读取配置只执行视频读取。运行区域告警时，使用 `configs/examples/video_run.yml`，填入视频及与本项目 YOLOv8 输入输出约定兼容的 TensorRT 引擎路径。

| CMake 选项 | 能力及附加依赖 |
| --- | --- |
| `EDGE_VIDEO_ENABLE_TENSORRT=ON` | 检测、跟踪和区域告警。需要 CUDA 与 TensorRT 开发环境及兼容引擎。 |
| `EDGE_VIDEO_ENABLE_V4L2=ON` | USB 摄像头输入。需要 FFmpeg `libavdevice`。 |
| `EDGE_VIDEO_ENABLE_CSI=ON` | CSI 摄像头输入。需要 GStreamer 开发库，以及 Jetson 的 Argus 和对应插件。 |
| `EDGE_VIDEO_ENABLE_HTTP=ON` | 查询 API 和告警网页。需要 cpp-httplib 与 nlohmann/json。 |

启用了 HTTP 的构建可以用 `edge_event_api <数据库路径> 127.0.0.1 8080 src/web` 提供本机告警查询。数据库由启用区域告警的 `edge_video` 运行生成。浏览器入口为 `http://127.0.0.1:8080/ui/`。

## 实现与来源

项目实现了采集与推理的衔接、人员轨迹更新、区域状态机、事件证据关联和查询流程。FFmpeg、GStreamer、OpenCV、TensorRT 和 SQLite 提供对应的底层能力。Frigate v0.18.2 是架构参考，目标框关联距离改编自其 `norfair_tracker.py`，许可声明见 [Frigate MIT 许可证](LICENSES/Frigate-MIT.txt)。

## 许可证

自研代码按 [MIT 许可证](LICENSE) 发布。
