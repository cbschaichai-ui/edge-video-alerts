#include "edge_video/events/zone.hpp"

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
        const edge_video::ConvexZone zone(
            "test_zone",
            {
                {0.25f, 0.25f},
                {0.75f, 0.25f},
                {0.75f, 0.75f},
                {0.25f, 0.75f}
            });

        require(
            zone.contains_bottom_center({40, 10, 60, 50}, 100, 100),
            "Inside point was rejected");

        require(
            !zone.contains_bottom_center({40, 0, 60, 20}, 100, 100),
            "Outside point was accepted");

        require(
            zone.contains_bottom_center({40, 40, 60, 75}, 100, 100),
            "Boundary point was rejected");

        require(
            zone.contains_bottom_center({20, 5, 30, 25}, 100, 100),
            "Vertex point was rejected");

        require(
            !zone.contains_bottom_center({40, 40, 60, 90}, 100, 100),
            "Box overlap must not replace bottom-center evaluation");

        require(
            zone.contains_bottom_center({80, 20, 120, 100}, 200, 200),
            "Normalized zone changed under image scaling");

        bool rejected = false;
        try {
            zone.contains_bottom_center({40, 10, 40, 50}, 100, 100);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        require(rejected, "Zero-width box was accepted");

        rejected = false;
        try {
            const edge_video::ConvexZone invalid_zone(
                "invalid",
                {
                    {0.25f, 0.25f},
                    {0.75f, 0.25f},
                    {0.50f, 0.50f},
                    {0.75f, 0.75f},
                    {0.25f, 0.75f}
                });
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        require(rejected, "Non-convex corner set was accepted");

        std::cout << "Zone checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}