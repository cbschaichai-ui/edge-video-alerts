#include "edge_video/inference/yolov8_postprocess.hpp"

#include <array>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
#include <string>

namespace {

void expect_indices(
    const char* name,
    const std::vector<edge_video::ModelCandidate>& actual,
    const std::vector<std::size_t>& expected)
{
    if (actual.size() != expected.size()) {
        throw std::runtime_error(std::string(name) + ": count mismatch");
    }

    for (std::size_t i = 0; i < expected.size(); ++i) {
        if (actual[i].source_index != expected[i]) {
            throw std::runtime_error(
                std::string(name) + ": selected index mismatch");
        }
    }

    std::cout << "PASS " << name << '\n';
}

void check_nms_rules()
{
    using edge_video::ModelCandidate;
    using edge_video::class_aware_nms;

    const ModelCandidate a{{0, 0, 100, 100}, 0.9F, 0, 0};
    const ModelCandidate b{{0, 0, 100, 100}, 0.8F, 0, 1};
    const ModelCandidate c{{0, 0, 100, 100}, 0.85F, 5, 2};
    const ModelCandidate d{{200, 0, 300, 100}, 0.7F, 0, 3};

    expect_indices("empty input", class_aware_nms({}), {});
    expect_indices(
        "same class suppression",
        class_aware_nms({b, a}),
        {0});
    expect_indices(
        "different classes and disjoint boxes",
        class_aware_nms({b, c, d, a}),
        {0, 2, 3});
    expect_indices(
        "maximum detections",
        class_aware_nms({d, c, a}, 0.45F, 1),
        {0});

    ModelCandidate tied = b;
    tied.confidence = a.confidence;
    expect_indices(
        "equal score ordering",
        class_aware_nms({tied, a}),
        {0});

    const ModelCandidate left{{0, 0, 3, 2}, 0.9F, 0, 10};
    const ModelCandidate right{{1, 0, 4, 2}, 0.8F, 0, 11};

    expect_indices(
        "IoU equal to threshold is retained",
        class_aware_nms({left, right}, 0.5F),
        {10, 11});
    expect_indices(
        "IoU above threshold is suppressed",
        class_aware_nms({left, right}, 0.49F),
        {10});

    bool invalid_rejected = false;
    try {
        class_aware_nms({a}, -0.1F);
    } catch (const std::invalid_argument&) {
        invalid_rejected = true;
    }

    if (!invalid_rejected) {
        throw std::runtime_error("Invalid NMS threshold was accepted");
    }

    std::cout << "PASS invalid threshold rejected\n";
}

void check_restore_rules()
{
    const auto transform =
        edge_video::make_letterbox_transform(320, 240);

    const edge_video::ModelCandidate inside{
        {20, 120, 220, 280}, 0.9F, 0, 0};

    const auto restored =
        edge_video::restore_detection(inside, transform);

    if (restored.box.x1 != 10.0F || restored.box.y1 != 20.0F
        || restored.box.x2 != 110.0F || restored.box.y2 != 100.0F
        || restored.class_id != inside.class_id
        || restored.confidence != inside.confidence) {
        throw std::runtime_error("Coordinate restoration mismatch");
    }

    std::cout << "PASS coordinate restoration and metadata\n";

    const edge_video::ModelCandidate outside{
        {-10, 0, 650, 650}, 0.8F, 0, 1};

    const auto clipped =
        edge_video::restore_detection(outside, transform);

    if (clipped.box.x1 != 0.0F || clipped.box.y1 != 0.0F
        || clipped.box.x2 != 320.0F || clipped.box.y2 != 240.0F) {
        throw std::runtime_error("Original boundary clipping mismatch");
    }

    std::cout << "PASS original boundary clipping\n";

    auto invalid_transform = transform;
    invalid_transform.scale = 0.0;

    bool rejected = false;
    try {
        edge_video::restore_detection(inside, invalid_transform);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }

    if (!rejected) {
        throw std::runtime_error("Zero scale was accepted");
    }

    std::cout << "PASS zero scale rejected\n";
}


int parse_dimension(const char* text)
{
    const std::string value(text);
    std::size_t consumed = 0;
    const int dimension = std::stoi(value, &consumed);

    if (consumed != value.size() || dimension <= 0) {
        throw std::invalid_argument("Expected a positive integer dimension");
    }

    return dimension;
}
} // namespace

int main(int argc, char* argv[])
{
    if ((argc != 3 && argc != 4 && argc != 6)
        || (argc == 4 && std::string(argv[3]) != "--nms")
        || (argc == 6 && std::string(argv[3]) != "--original")) {
        std::cerr << "Usage: " << argv[0]
                  << " <output.bin> <result.csv>"
                  << " [--nms | --original width height]\n";
        return 2;
    }

    const bool restore_original = argc == 6;
    const bool use_nms = argc == 4 || restore_original;

    try {
        edge_video::LetterboxTransform transform;

        if (restore_original) {
            transform = edge_video::make_letterbox_transform(
                parse_dimension(argv[4]),
                parse_dimension(argv[5]));
        }

        constexpr std::size_t elements = 1 * 84 * 8400;
        constexpr std::size_t bytes = elements * sizeof(float);

        if (use_nms) {
            check_nms_rules();
        }

        if (restore_original) {
            check_restore_rules();
        }

        std::ifstream input(argv[1], std::ios::binary | std::ios::ate);
        if (!input) {
            throw std::runtime_error("Failed to open output tensor");
        }

        if (input.tellg() != static_cast<std::streamoff>(bytes)) {
            throw std::runtime_error("Output tensor byte count mismatch");
        }

        std::vector<float> raw_output(elements);
        input.seekg(0, std::ios::beg);

        if (!input.read(
                reinterpret_cast<char*>(raw_output.data()),
                static_cast<std::streamsize>(bytes))) {
            throw std::runtime_error("Failed to read output tensor");
        }

        const auto decoded =
            edge_video::decode_yolov8_candidates(raw_output, 0.25F);

        const auto candidates = use_nms
            ? edge_video::class_aware_nms(decoded, 0.45F, 300)
            : decoded;

        std::ofstream csv(argv[2]);
        if (!csv) {
            throw std::runtime_error("Failed to open candidate CSV");
        }

        csv << "source_index,class_id,confidence,x1,y1,x2,y2\n";
        csv << std::setprecision(std::numeric_limits<float>::max_digits10);

        std::array<std::size_t, 80> counts{};

        for (const auto& candidate : candidates) {
            edge_video::BoundingBox box = candidate.model_box;

            if (restore_original) {
                const auto detection =
                    edge_video::restore_detection(candidate, transform);
                box = detection.box;
            }

            csv << candidate.source_index << ','
                << candidate.class_id << ','
                << candidate.confidence << ','
                << box.x1 << ','
                << box.y1 << ','
                << box.x2 << ','
                << box.y2 << '\n';

            ++counts[static_cast<std::size_t>(candidate.class_id)];
        }


        csv.close();
        if (!csv) {
            throw std::runtime_error("Failed to write candidate CSV");
        }

        std::cout << "Candidates before NMS: "
                  << decoded.size() << '\n';

        if (use_nms) {
            std::cout << "Candidates after NMS: "
                      << candidates.size() << '\n';
        }

        for (std::size_t class_id = 0; class_id < counts.size(); ++class_id) {
            if (counts[class_id] != 0) {
                std::cout << "Class " << class_id
                          << ": " << counts[class_id] << '\n';
            }
        }

        std::cout << "Coordinate space: "
                  << (restore_original ? "original image" : "model input")
                  << '\n';
        std::cout << "Saved: " << argv[2] << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Candidate probe failed: " << error.what() << '\n';
        return 1;
    }
}