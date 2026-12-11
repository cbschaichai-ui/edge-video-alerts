/*
 * 应用入口：加载运行 YAML，创建独立输出目录并拥有运行日志流。
 * 配置与业务状态在 CPU；TensorRT runner 仍拥有 GPU 推理资源。
 * 串联文件、V4L2 或 Argus CSI 取帧、检测、跟踪与事件存储；EOF 或停止请求统一收尾。
 * USB MJPEG 采集线程持续读包、发布预览和填充录像缓存，主循环从单帧缓冲取得最新 BGR。
 * CSI 主循环提交 BGR 帧，由后台线程编码并发布 JPEG。
 * 主循环记录 CSI 预览计时和待处理帧覆盖计数。
 * CSI 有区域规则时由独立证据线程按序保存抓拍并入库，正常停止时等写入收尾。
 * CSI 和 USB MJPEG 共享独立的事件录像逻辑，按媒体时间缓存压缩帧并在后台导出。
 * 信号处理仅记录请求，主循环在帧边界停止并回收 USB 非阻塞采集线程，再执行业务清理。
 * 业务数据库/抓拍路径来自 RunPaths，不再依赖调试图片路径。
 */
#include "edge_video/video/ffmpeg_reader.hpp"
#include "edge_video/video/usb_frame_capture.hpp"
#ifdef EDGE_VIDEO_WITH_CSI
#include "edge_video/video/gstreamer_csi_reader.hpp"
#include "edge_video/visualization/csi_preview_publisher.hpp"
#endif
#include "edge_video/core/detection_result.hpp"
#ifdef EDGE_VIDEO_WITH_TENSORRT
#include "edge_video/inference/preprocess.hpp"
#include "edge_video/inference/trt_runner.hpp"
#include "edge_video/inference/yolov8_postprocess.hpp"
#endif

#include "edge_video/tracking/person_tracker.hpp"
#include "edge_video/events/zone.hpp"
#include "edge_video/recording/event_clip_recorder.hpp"
#include "edge_video/runtime/zone_event_processor.hpp"
#include "edge_video/runtime/run_config.hpp"
#include "edge_video/runtime/stop_request.hpp"
#include "edge_video/visualization/frame_annotation.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <vector>
#include <chrono>
#include <cstdlib>
#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <memory>
#include <iomanip>
#include <optional>

#include <opencv2/imgcodecs.hpp>

namespace {

int run_application(
    int argc, char* argv[], const edge_video::StopRequest& stop_request)
{
    if ((argc != 3 && argc != 5) || std::string(argv[1]) != "--config" ||
        (argc == 5 && (std::string(argv[3]) != "--run-id" ||
                       std::string(argv[4]).empty()))) {
        std::cerr << "Usage: " << argv[0]
                  << " --config <run.yml> [--run-id <unique_id>]\n";
        return 2;
    }

    std::ofstream log;
    try {
        const auto run_config = edge_video::load_run_config(
            argv[2], argc == 5 ? argv[4] : "");
#ifndef EDGE_VIDEO_WITH_TENSORRT
        if (!run_config.engine_path.empty()) {
            throw std::runtime_error("This build does not include TensorRT support");
        }
#endif
        const auto paths = edge_video::create_run_paths(run_config);
        log.open(paths.log);
        if (!log) {
            throw std::runtime_error("Failed to open run log: " + paths.log.string());
        }
        log.exceptions(std::ios::badbit | std::ios::failbit);
        std::ostream& output = log;
        std::cerr << "Run directory: " << paths.directory.string()
                  << "\nRun log: " << paths.log.string() << '\n';
        output << "Source: " << run_config.source_id
               << ", run=" << run_config.run_id
               << "\nVideo: " << run_config.video_path.string()
               << "\nEngine: " << run_config.engine_path.string()
               << "\nZone config: " << run_config.zone_config.string() << '\n';
#ifdef EDGE_VIDEO_WITH_TENSORRT
        std::unique_ptr<edge_video::TrtRunner> runner;

        if (!run_config.engine_path.empty()) {
            runner = std::make_unique<edge_video::TrtRunner>(run_config.engine_path.string());
            output << "Detection: TensorRT person detection\n";
        } else {
            output << "Detection: disabled\n";
        }
#else
        output << "Detection: disabled\n";
#endif

        std::unique_ptr<edge_video::ConvexZone> zone;
        edge_video::ZoneRuleConfig zone_rules;

        if (!run_config.zone_config.empty()) {
            const auto config = edge_video::load_zone_config(run_config.zone_config.string());

            zone = std::make_unique<edge_video::ConvexZone>(config.zone);
            zone_rules = config.rules;

            output << "Zone loaded: " << zone->id()
                      << ", vertices=" << zone->vertices().size()
                      << ", dwell_seconds=" << zone_rules.dwell_seconds
                      << ", missing_timeout_seconds="
                      << zone_rules.missing_timeout_seconds
                      << '\n';
        }

        const bool mjpeg_camera =
            run_config.v4l2 && run_config.v4l2->input_format == "mjpeg";
        std::optional<edge_video::FfmpegVideoReader> ffmpeg_reader;
#ifdef EDGE_VIDEO_WITH_CSI
        std::optional<edge_video::GstreamerCsiReader> csi_reader;
#endif
        if (run_config.csi_sensor_id) {
#ifdef EDGE_VIDEO_WITH_CSI
            csi_reader.emplace(
                *run_config.csi_sensor_id, run_config.source_id, run_config.run_id);
            output << "Backend: GStreamer Argus, sensor-id="
                   << *run_config.csi_sensor_id << '\n';
#else
            throw std::runtime_error("This build does not include CSI support");
#endif
        } else {
            ffmpeg_reader.emplace(
                run_config.video_path.string(), run_config.source_id,
                run_config.run_id, run_config.v4l2, mjpeg_camera);
            output << "Backend: FFmpeg C API\n";
        }

        edge_video::Frame frame;
        edge_video::Frame retained_first;

        edge_video::PersonTracker tracker(run_config.source_id, run_config.run_id);

        std::uint64_t frame_count = 0;
        std::uint64_t inference_count = 0;
        std::uint64_t tracking_count = 0;

        bool saved_track_frame = false;

        std::unique_ptr<edge_video::ZoneEventProcessor> zone_processor;
        if (zone) {
            zone_processor = std::make_unique<edge_video::ZoneEventProcessor>(
                run_config.source_id, run_config.run_id, *zone, zone_rules,
                paths.snapshots, paths.database, run_config.csi_sensor_id.has_value());

            output << "Event database: " << paths.database.string() << '\n';
            if (run_config.csi_sensor_id) {
                output << "Evidence persistence: CSI background worker\n";
            }
        }

        std::unique_ptr<edge_video::EventClipRecorder> clip_recorder;
        if (zone && (run_config.csi_sensor_id || mjpeg_camera)) {
            try {
                clip_recorder = std::make_unique<edge_video::EventClipRecorder>(
                    paths.directory / "clips", zone_rules.dwell_seconds);
                output << "Event clips: enabled\n";
            } catch (const std::exception& error) {
                output << "Event clips disabled: " << error.what() << '\n';
            }
        }

        using Clock = std::chrono::steady_clock;
        using Milliseconds = std::chrono::duration<double, std::milli>;

        double read_convert_ms = 0.0;
        double preprocess_ms = 0.0;
        double infer_call_ms = 0.0;
        double postprocess_ms = 0.0;
        double tracking_ms = 0.0;

        std::filesystem::path preview_directory;
        if (const char* directory = std::getenv("EDGE_VIDEO_PREVIEW_DIR")) {
            preview_directory = directory;
        }
        auto next_preview = Clock::now();

#ifdef EDGE_VIDEO_WITH_CSI
        std::optional<edge_video::CsiPreviewPublisher> csi_preview;
        if (csi_reader && (!preview_directory.empty() || clip_recorder)) {
            try {
                csi_preview.emplace(preview_directory, clip_recorder.get());
                output << "Preview: CSI background JPEG encoder\n";
            } catch (const std::exception& error) {
                output << "Preview disabled: " << error.what() << '\n';
                output.flush();
            }
        }
#endif

        bool packet_preview = false;
        std::string packet_preview_error;
        if ((!preview_directory.empty() || clip_recorder) && run_config.v4l2 && ffmpeg_reader) {
            packet_preview = ffmpeg_reader->set_mjpeg_packet_callback(
                [directory = preview_directory, recorder = clip_recorder.get(),
                 &packet_preview_error](const std::uint8_t* data, std::size_t size,
                    const std::optional<edge_video::MediaTimestamp>& timestamp) mutable {
                    if (recorder && timestamp) {
                        recorder->add_jpeg(*timestamp,
                            std::vector<std::uint8_t>(data, data + size));
                    }
                    if (directory.empty()) {
                        return;
                    }

                    try {
                        const auto temporary = directory / "next.jpg";
                        const auto latest = directory / "latest.jpg";

                        std::ofstream jpeg(temporary, std::ios::binary);
                        jpeg.exceptions(std::ios::badbit | std::ios::failbit);
                        jpeg.write(
                            reinterpret_cast<const char*>(data),
                            static_cast<std::streamsize>(size));
                        jpeg.close();

                        std::filesystem::rename(temporary, latest);
                    } catch (const std::exception& error) {
                        packet_preview_error = error.what();
                        std::cerr << "Preview disabled: " << packet_preview_error << '\n';
                        directory.clear();
                    }
                });

            if (packet_preview) {
                output << "Preview: original V4L2 MJPEG packets\n";
            }
        }

        const auto loop_start = Clock::now();
        // The recorder and callback state must outlive the capture thread.
        std::optional<edge_video::UsbFrameCapture> usb_capture;
        if (mjpeg_camera && ffmpeg_reader) {
            usb_capture.emplace(*ffmpeg_reader);
            output << "USB capture: background MJPEG reader, latest detection frame only\n";
        }
        auto last_usb_frame_start = loop_start;
        double max_usb_processing_gap_ms = 0.0;
        int stop_signal = 0;

        while (true) {
            stop_signal = stop_request.signal_number();
            if (stop_signal != 0) {
                output << "Read stopped: "
                       << (stop_signal == SIGINT ? "SIGINT" : "SIGTERM")
                       << '\n';
                break;
            }
            const auto read_start = Clock::now();
#ifdef EDGE_VIDEO_WITH_CSI
            std::optional<double> csi_sample_age_at_pull_ms;
#endif
            const auto status = [&] {
                if (usb_capture) {
                    return usb_capture->read(frame);
                }
#ifdef EDGE_VIDEO_WITH_CSI
                if (csi_reader) {
                    return csi_reader->read(
                        frame, csi_preview ? &csi_sample_age_at_pull_ms : nullptr);
                }
#endif
                return ffmpeg_reader->read(frame);
            }();
            const auto read_end = Clock::now();

            if (status == edge_video::ReadStatus::NoFrame) {
                if (zone_processor) {
                    zone_processor->poll_persistence(output);
                }
                continue;
            }

            if (status == edge_video::ReadStatus::EndOfStream) {
                output << "Read stopped: EOF\n";
                break;
            }

            if (status != edge_video::ReadStatus::FrameReady) {
                throw std::runtime_error("Unexpected read status");
            }

            read_convert_ms +=
                Milliseconds(read_end - read_start).count();

            ++frame_count;
            const auto capture_sequence = frame.sequence;
            if (usb_capture) {
                // Preserve the media timestamp and keep the tracker's update IDs consecutive.
                frame.sequence = frame_count;
                if (frame_count > 1) {
                    max_usb_processing_gap_ms = std::max(
                        max_usb_processing_gap_ms,
                        Milliseconds(read_end - last_usb_frame_start).count());
                }
                last_usb_frame_start = read_end;
            }

#ifdef EDGE_VIDEO_WITH_CSI
            if (csi_preview) {
                csi_preview->submit(frame, csi_sample_age_at_pull_ms);
            }
#endif
            if (!run_config.csi_sensor_id &&
                !packet_preview &&
                !preview_directory.empty() &&
                read_end >= next_preview) {
                try {
                    const auto temporary = preview_directory / "next.jpg";
                    const auto latest = preview_directory / "latest.jpg";

                    if (!cv::imwrite(temporary.string(), frame.image)) {
                        throw std::runtime_error("Failed to encode preview JPEG");
                    }
                    std::filesystem::rename(temporary, latest);
                    next_preview = Clock::now() + std::chrono::milliseconds(200);
                } catch (const std::exception& error) {
                    output << "Preview disabled: " << error.what() << '\n';
                    output.flush();
                    preview_directory.clear();
                }
            }

            edge_video::DetectionResult result(frame);
            std::vector<edge_video::Track> tracks;

#ifdef EDGE_VIDEO_WITH_TENSORRT
            if (runner) {
                const auto preprocess_start = Clock::now();

                const auto prepared =
                    edge_video::preprocess_bgr_cpu(frame.image);

                const auto preprocess_end = Clock::now();

                const auto tensor_output = runner->infer(prepared.tensor);

                const auto infer_end = Clock::now();

                const auto candidates =
                    edge_video::decode_yolov8_candidates(tensor_output, 0.25F);
                const auto selected =
                    edge_video::class_aware_nms(candidates, 0.45F, 300);

                for (const auto& candidate : selected) {
                    if (candidate.class_id == 0) {
                        result.detections.push_back(
                            edge_video::restore_detection(
                                candidate, prepared.transform));
                    }
                }

                const auto postprocess_end = Clock::now();

                preprocess_ms +=
                    Milliseconds(
                        preprocess_end - preprocess_start).count();
                infer_call_ms +=
                    Milliseconds(infer_end - preprocess_end).count();
                postprocess_ms +=
                    Milliseconds(postprocess_end - infer_end).count();

                ++inference_count;

                const auto tracking_start = Clock::now();

                tracks = tracker.update(result);

                tracking_ms +=
                    Milliseconds(Clock::now() - tracking_start).count();
                ++tracking_count;

                if (frame_count <= 5 || frame_count % 30 == 0) {
                    output << "Detection result: source="
                              << result.source_id
                              << ", run=" << result.run_id
                              << ", sequence=" << result.sequence
                              << ", persons="
                              << result.detections.size() << '\n';
                }
            }
#endif

            std::vector<edge_video::Track> visible_tracks;

            for (const auto& track : tracks) {
                if (track.state == edge_video::TrackState::Confirmed &&
                    track.missed_updates == 0) {
                    visible_tracks.push_back(track);
                }
            }

            if (tracking_count > 0 &&
                (frame_count <= 5 || frame_count % 10 == 0)) {
                output << "Tracking result: source=" << result.source_id
                          << ", run=" << result.run_id
                          << ", sequence=" << result.sequence
                          << ", retained=" << tracks.size()
                          << ", visible=" << visible_tracks.size()
                          << ", ids=[";

                for (const auto& track : visible_tracks) {
                    output << track.track_id << ' ';
                }

                output << "]\n";
            }

            if (zone_processor) {
                const auto events = zone_processor->update(
                    frame, result, visible_tracks,
                    frame_count <= 5 || frame_count % 10 == 0,
                    output);
                if (clip_recorder) {
                    for (const auto& event : events) {
                        clip_recorder->on_event(event);
                    }
                    if (frame.media_timestamp) {
                        clip_recorder->advance(*frame.media_timestamp);
                    }
                }
            }

            const bool sample_track_frame =
                frame_count == 10 ||
                frame_count == 20 ||
                frame_count == 30;

            if (!visible_tracks.empty() &&
                (!saved_track_frame || sample_track_frame)) {
                const auto annotated_path = edge_video::save_tracking_frame(
                    paths.first_frame.string(), frame, visible_tracks, zone.get());

                saved_track_frame = true;

                output << "Saved tracked frame: " << annotated_path.string()
                          << ", sequence=" << result.sequence
                          << ", visible=" << visible_tracks.size()
                          << '\n';
            }

            if (frame_count <= 5 || frame_count % 30 == 0) {
                output << "Media timestamp: source="
                          << frame.source_id
                          << ", run=" << frame.run_id
                          << ", sequence=" << frame.sequence;

                if (frame.media_timestamp.has_value()) {
                    const edge_video::MediaTimestamp& media_time =
                        frame.media_timestamp.value();

                    output << ", pts=" << media_time.pts
                              << ", time_base="
                              << media_time.time_base_num << '/'
                              << media_time.time_base_den;
                } else {
                    output << ", pts=unknown";
                }

                output << '\n';
            }

            if (frame_count == 1) {
                output << "Frame: " << frame.image.cols << 'x'
                          << frame.image.rows
                          << ", channels="
                          << frame.image.channels() << '\n';

                retained_first = frame;

                output << "Result metadata: source="
                          << result.source_id
                          << ", run=" << result.run_id
                          << ", sequence=" << result.sequence
                          << ", size=" << result.image_width
                          << 'x' << result.image_height << '\n';

                if (!cv::imwrite(paths.first_frame.string(), frame.image)) {
                    throw std::runtime_error(
                        "Failed to save first frame");
                }

                output << "Saved: " << paths.first_frame.string() << '\n';
            }

            if (frame_count % 30 == 0) {
                const auto interval =
                    frame.received_at - retained_first.received_at;

                const auto since_first_us =
                    std::chrono::duration_cast<std::chrono::microseconds>(
                        interval).count();

                output << "Frames read: " << frame_count
                          << ", sequence=" << frame.sequence
                          << ", since_first_us=" << since_first_us
                          << '\n';
                if (usb_capture) {
                    const auto stats = usb_capture->stats();
                    output << "USB capture timing: capture_sequence=" << capture_sequence
                           << ", captured=" << stats.captured
                           << ", processed=" << frame_count
                           << ", overwritten=" << stats.overwritten
                           << ", max_processing_gap_ms=" << max_usb_processing_gap_ms
                           << '\n';
                }
#ifdef EDGE_VIDEO_WITH_CSI
                if (csi_preview) {
                    const auto stats = csi_preview->stats();
                    if (!stats.error.empty()) {
                        output << "Preview disabled: " << stats.error << '\n';
                        csi_preview.reset();
                    } else if (stats.published > 0) {
                        output << "CSI preview timing: sequence=" << stats.sequence
                               << ", sample_age_at_pull_ms=";
                        if (stats.sample_age_at_pull_ms) {
                            output << *stats.sample_age_at_pull_ms;
                        } else {
                            output << "unavailable";
                        }
                        output << ", pull_to_publish_ms=" << stats.pull_to_publish_ms
                               << ", published=" << stats.published
                               << ", overwritten=" << stats.overwritten << '\n';
                    }
                }
#endif
                output.flush();
            }
        }

        const auto loop_end = Clock::now();

        if (usb_capture) {
            usb_capture->stop();
            const auto stats = usb_capture->stats();
            output << "USB capture total: captured=" << stats.captured
                   << ", processed=" << frame_count
                   << ", overwritten=" << stats.overwritten
                   << ", max_processing_gap_ms=" << max_usb_processing_gap_ms << '\n';
        }
        if (!packet_preview_error.empty()) {
            output << "Preview disabled: " << packet_preview_error << '\n';
        }

#ifdef EDGE_VIDEO_WITH_CSI
        if (csi_preview) {
            csi_preview->stop();
            const auto stats = csi_preview->stats();
            if (!stats.error.empty()) {
                output << "Preview disabled: " << stats.error << '\n';
            }
            output << "CSI preview total: published=" << stats.published
                   << ", overwritten=" << stats.overwritten << '\n';
        }
#endif

        if (frame_count == 0 && stop_signal == 0) {
            throw std::runtime_error("Failed to read the first frame");
        }

        if (zone_processor) {
            zone_processor->finish(output);
        }
        if (clip_recorder) {
            clip_recorder->finish();
        }

        if (frame_count > 0) {
            const std::string retained_path =
                std::string(paths.first_frame.string()) + ".retained.png";

            if (!cv::imwrite(retained_path, retained_first.image)) {
                throw std::runtime_error("Failed to save retained frame");
            }

            output << "Retained first sequence: "
                      << retained_first.sequence << '\n';
            output << "Saved retained first frame: "
                      << retained_path << '\n';
        }
        output << "Frames read total: " << frame_count << '\n';
        output << "Frames inferred total: "
                  << inference_count << '\n';

        const double loop_ms =
            Milliseconds(loop_end - loop_start).count();

        output << std::fixed << std::setprecision(3);

        if (frame_count > 0) {
            output << "Timing average ms/frame: "
                      << (usb_capture ? "wait_latest=" : "read_convert=")
                      << read_convert_ms / static_cast<double>(frame_count)
                      << '\n';
        }

        if (inference_count > 0) {
            const double count = static_cast<double>(inference_count);

            output << "Timing average ms/inferred_frame:"
                      << " preprocess=" << preprocess_ms / count
                      << ", infer_call=" << infer_call_ms / count
                      << ", postprocess=" << postprocess_ms / count
                      << '\n';
        }

        output << "Timing loop: total_ms=" << loop_ms;

        if (loop_ms > 0.0) {
            output << ", throughput_fps="
                      << static_cast<double>(frame_count)
                             * 1000.0 / loop_ms;
        }

        output << '\n';

        output << "Frames tracked total: "
                  << tracking_count << '\n';

        output << "Event snapshots saved: "
                  << (zone_processor ? zone_processor->snapshots_saved() : 0)
                  << '\n';

        if (zone_processor) {
            zone_processor->print_summary(output);
        }

        if (tracking_count > 0) {
            output << "Tracking update average ms/frame: "
                      << tracking_ms /
                             static_cast<double>(tracking_count)
                      << '\n';
        }

        output << '\n';

        log.flush();
        std::cerr << (stop_signal == 0 ? "Run completed. Log: " : "Run stopped cleanly. Log: ")
                  << paths.log.string() << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        if (log.is_open()) {
            log.exceptions(std::ios::goodbit);
            log << "Run failed: " << error.what() << '\n';
            log.flush();
        }
        return 1;
    }
}

} // namespace

int main(int argc, char* argv[])
{
    try {
        // 守卫覆盖应用和资源析构阶段；所有业务资源释放后才恢复信号处理方式。
        edge_video::StopRequest stop_request;
        return run_application(argc, argv, stop_request);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
