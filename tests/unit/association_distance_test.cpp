#include "edge_video/tracking/association_distance.hpp"

#include <cmath>
#include <exception>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {

void expect_distance(
    const char* name,
    const edge_video::BoundingBox& detection,
    const edge_video::BoundingBox& estimate,
    double expected)
{
    const double actual =
        edge_video::normalized_box_distance(detection, estimate);

    if (!std::isfinite(actual) ||
        std::abs(actual - expected) > 1e-9) {
        std::cerr << name
                  << ": expected=" << expected
                  << ", actual=" << actual << '\n';
        throw std::runtime_error("Unexpected association distance");
    }
}

void expect_rejected(
    const edge_video::BoundingBox& detection,
    const edge_video::BoundingBox& estimate)
{
    const double actual =
        edge_video::normalized_box_distance(detection, estimate);

    if (!std::isinf(actual) || actual <= 0.0) {
        throw std::runtime_error(
            "Invalid box must produce positive infinity");
    }
}

} // namespace

int main()
{
    try {
        const edge_video::BoundingBox estimate{
            100.0f, 100.0f, 140.0f, 200.0f
        };

        expect_distance("same box", estimate, estimate, 0.0);

        expect_distance(
            "horizontal shift",
            {120.0f, 100.0f, 160.0f, 200.0f},
            estimate,
            0.5);

        expect_distance(
            "vertical shift",
            {100.0f, 110.0f, 140.0f, 210.0f},
            estimate,
            0.1);

        expect_distance(
            "non-overlapping boxes",
            {150.0f, 100.0f, 190.0f, 200.0f},
            estimate,
            1.25);

        expect_distance(
            "half width",
            {110.0f, 100.0f, 130.0f, 200.0f},
            estimate,
            1.0);

        const edge_video::BoundingBox zero_width{
            100.0f, 100.0f, 100.0f, 200.0f
        };
        const edge_video::BoundingBox reversed_height{
            100.0f, 200.0f, 140.0f, 100.0f
        };

        edge_video::BoundingBox non_finite = estimate;
        non_finite.x1 = std::numeric_limits<float>::quiet_NaN();

        expect_rejected(zero_width, estimate);
        expect_rejected(estimate, zero_width);
        expect_rejected(reversed_height, estimate);
        expect_rejected(non_finite, estimate);
        expect_rejected(estimate, non_finite);

        std::cout << "Association distance checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }

}