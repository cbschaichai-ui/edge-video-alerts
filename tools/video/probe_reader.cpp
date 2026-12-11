#include "edge_video/video/ffmpeg_reader.hpp"

#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>

#include <opencv2/imgcodecs.hpp>

int main(int argc, char* argv[])
{
    if (argc != 5) {
        std::cerr << "Usage: " << argv[0]
                  << " <video_path> <output_png> <source_id> <run_id>\n";
        return 2;
    }

    try {
        edge_video::FfmpegVideoReader reader(
            argv[1], argv[3], argv[4]);

        edge_video::Frame frame;
        edge_video::Frame retained_first;

        std::uint64_t frame_count = 0;
        edge_video::ReadStatus status = edge_video::ReadStatus::NoFrame;

        while ((status = reader.read(frame)) ==
               edge_video::ReadStatus::FrameReady) {
            ++frame_count;

            if (frame_count == 1) {
                retained_first = frame;
            }

            std::cout << "Frame: n=" << frame_count
                      << ", sequence=" << frame.sequence
                      << ", size=" << frame.image.cols << 'x'
                      << frame.image.rows;

            if (frame.media_timestamp.has_value()) {
                const edge_video::MediaTimestamp& timestamp =
                    frame.media_timestamp.value();

                std::cout << ", pts=" << timestamp.pts
                          << ", time_base="
                          << timestamp.time_base_num << '/'
                          << timestamp.time_base_den;
            } else {
                std::cout << ", pts=unknown";
            }

            std::cout << '\n';
        }

        if (status != edge_video::ReadStatus::EndOfStream) {
            throw std::runtime_error("Unexpected read status");
        }

        std::cout << "Read stopped: EOF\n";

        if (frame_count == 0) {
            throw std::runtime_error("No decoded frames");
        }

        const edge_video::Frame last_frame = frame;

        if (reader.read(frame) != edge_video::ReadStatus::EndOfStream ||
            frame.sequence != last_frame.sequence ||
            frame.image.data != last_frame.image.data ||
            frame.received_at != last_frame.received_at) {
            throw std::runtime_error("EOF was not stable");
        }

        std::cout << "EOF repeat: yes\n";

        if (!cv::imwrite(argv[2], retained_first.image)) {
            throw std::runtime_error("Failed to save first frame");
        }

        std::cout << "Retained first sequence: "
                  << retained_first.sequence << '\n';
        std::cout << "Saved: " << argv[2] << '\n';
        std::cout << "Frames read total: " << frame_count << '\n';

        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FFmpeg reader failed: "
                  << error.what() << '\n';
        return 1;
    }
}