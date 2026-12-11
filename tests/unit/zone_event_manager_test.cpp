#include "edge_video/events/zone_event_manager.hpp"

#include <exception>
#include <iostream>
#include <stdexcept>

namespace {

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

} // namespace

int main()
{
    try {
        using Transition = edge_video::ZoneTransition;
        edge_video::ConvexZone zone(
            "test_zone", {{0.0f, 0.0f}, {1.0f, 0.0f},
                          {1.0f, 1.0f}, {0.0f, 1.0f}});
        edge_video::ZoneEventManager manager("test", "run", zone, {});
        edge_video::Frame frame;
        frame.source_id = "test";
        frame.run_id = "run";
        frame.image = cv::Mat::zeros(100, 100, CV_8UC3);

        edge_video::Track track;
        track.track_id = 3;
        track.state = edge_video::TrackState::Confirmed;
        track.last_detection.box = {10.0f, 10.0f, 30.0f, 50.0f};

        const auto update = [&](std::int64_t pts, bool visible) {
            ++frame.sequence;
            frame.media_timestamp = edge_video::MediaTimestamp{pts, 1, 10};
            return manager.update(
                edge_video::DetectionResult(frame),
                visible ? std::vector<edge_video::Track>{track}
                        : std::vector<edge_video::Track>{});
        };

        auto result = update(0, true);
        require(result.events.size() == 1 &&
                result.events[0].transition == Transition::Entered &&
                result.events[0].event_id == 1 &&
                result.events[0].entered_box.has_value(),
                "Initial entry is invalid");
        require(update(5, false).events.empty(), "Short gap ended event");

        result = update(10, true);
        require(result.events.size() == 2, "Expected lost and re-entry");
        require(result.events[0].transition == Transition::Lost &&
                result.events[0].event_id == 1 &&
                !result.events[0].entered_box.has_value(),
                "Old event identity was overwritten");
        require(result.events[1].transition == Transition::Entered &&
                result.events[1].event_id == 2 &&
                result.events[1].entered_box.has_value(),
                "Re-entry did not create new evidence identity");

        result = update(20, true);
        require(result.events.size() == 1 &&
                result.events[0].transition == Transition::DwellReached &&
                result.events[0].event_id == 2,
                "Dwell event identity changed");

        const auto ended = manager.finish();
        require(ended.size() == 1 &&
                ended[0].transition == Transition::StreamEnded &&
                ended[0].event_id == 2 && ended[0].sequence == 4 &&
                ended[0].media_seconds == 2.0 &&
                !ended[0].entered_box.has_value(),
                "EOF identity or timestamp is invalid");
        require(manager.active_count() == 0 &&
                manager.events_started() == 2 &&
                manager.transitions_total() == 5 &&
                manager.finish().empty(),
                "EOF cleanup or counters are invalid");

        bool rejected = false;
        try {
            update(30, true);
        } catch (const std::logic_error&) {
            rejected = true;
        }
        require(rejected, "Update after EOF was accepted");
        std::cout << "Zone event manager checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
