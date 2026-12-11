#include "edge_video/tracking/person_tracker.hpp"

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

edge_video::DetectionResult make_result(
    std::uint64_t sequence,
    const std::vector<edge_video::BoundingBox>& boxes)
{
    edge_video::Frame frame;
    frame.source_id = "test";
    frame.run_id = "tracking";
    frame.sequence = sequence;

    // Only the dimensions are used; no image processing occurs.
    frame.image = cv::Mat(576, 768, CV_8UC3);

    edge_video::DetectionResult result(frame);

    for (const auto& box : boxes) {
        result.detections.push_back(
            edge_video::Detection{box, 0.9f, 0});
    }

    return result;
}

} // namespace

int main()
{
    try {
        edge_video::PersonTrackerConfig config;
        config.min_confirmed_hits = 2;
        config.max_missed_updates = 1;

        edge_video::PersonTracker tracker("test", "tracking", config);

        const auto first = tracker.update(make_result(
            1, {{100, 100, 140, 200}, {400, 100, 440, 200}}));

        require(first.size() == 2, "Expected two new tracks");
        require(first[0].track_id == 1 && first[1].track_id == 2,
                "Unexpected initial IDs");
        require(first[0].state == edge_video::TrackState::Tentative,
                "New track must be tentative");

        // Reverse detection order: identity must follow position.
        auto tracks = tracker.update(make_result(
            2, {{402, 100, 442, 200}, {102, 100, 142, 200}}));

        require(tracks.size() == 2, "Unexpected track count");
        require(tracks[0].track_id == 1 &&
                    tracks[0].last_detection.box.x1 == 102,
                "First identity did not follow its detection");
        require(tracks[1].track_id == 2 &&
                    tracks[1].last_detection.box.x1 == 402,
                "Second identity did not follow its detection");
        require(tracks[0].state == edge_video::TrackState::Confirmed &&
                    tracks[1].state == edge_video::TrackState::Confirmed,
                "Tracks were not confirmed");

        tracks = tracker.update(make_result(
            3, {{104, 100, 144, 200}}));

        require(tracks.size() == 2 &&
                    tracks[1].missed_updates == 1 &&
                    tracks[1].last_seen_sequence == 2,
                "Missing track was not retained correctly");

        tracks = tracker.update(make_result(
            4, {{106, 100, 146, 200}}));

        require(tracks.size() == 1 && tracks[0].track_id == 1,
                "Expired track was not removed");

        tracks = tracker.update(make_result(
            5, {{108, 100, 148, 200}, {404, 100, 444, 200}}));

        require(tracks.size() == 2 && tracks[1].track_id == 3,
                "Removed ID must not be reused");

        tracks = tracker.update(make_result(6, {}));
        require(tracks.size() == 2, "Tracks expired too early");

        tracks = tracker.update(make_result(7, {}));
        require(tracks.empty(), "Missing tracks did not expire");

        bool rejected = false;
        try {
            tracker.update(make_result(7, {}));
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        require(rejected, "Repeated sequence was accepted");

        auto wrong_source = make_result(8, {});
        wrong_source.source_id = "other";
        rejected = false;
        try {
            tracker.update(wrong_source);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        require(rejected, "Wrong source was accepted");

        tracks = tracker.update(make_result(
            8, {{100, 100, 140, 200}}));

        require(tracks.size() == 1 && tracks[0].track_id == 4,
                "Rejected input changed sequence or ID state");
        require(first[0].state == edge_video::TrackState::Tentative,
                "Returned snapshot changed after another update");

        std::cout << "Person tracker checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}