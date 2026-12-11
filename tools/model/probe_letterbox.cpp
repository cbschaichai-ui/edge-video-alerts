#include "edge_video/inference/letterbox.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {

struct TestCase {
    int source_width;
    int source_height;
    double scale;
    int resized_width;
    int resized_height;
    int left;
    int top;
    int right;
    int bottom;
};

} // namespace

int main()
{
    try {
        const TestCase cases[] = {
            {810, 1080, 640.0 / 1080.0, 480, 640, 80, 0, 80, 0},
            {960, 540, 640.0 / 960.0, 640, 360, 0, 140, 0, 140},
            {320, 240, 2.0, 640, 480, 0, 80, 0, 80},
            {1000, 501, 0.64, 640, 321, 0, 159, 0, 160},
            {1280, 721, 0.5, 640, 360, 0, 140, 0, 140},
        };

        for (const TestCase& expected : cases) {
            const auto actual = edge_video::make_letterbox_transform(
                expected.source_width, expected.source_height);

            if (std::abs(actual.scale - expected.scale) > 1e-12
                || actual.resized_width != expected.resized_width
                || actual.resized_height != expected.resized_height
                || actual.pad_left != expected.left
                || actual.pad_top != expected.top
                || actual.pad_right != expected.right
                || actual.pad_bottom != expected.bottom) {
                throw std::runtime_error("Letterbox geometry mismatch");
            }

            std::cout << "PASS " << expected.source_width << 'x'
                      << expected.source_height << " -> "
                      << actual.resized_width << 'x'
                      << actual.resized_height
                      << ", padding L/T/R/B="
                      << actual.pad_left << '/'
                      << actual.pad_top << '/'
                      << actual.pad_right << '/'
                      << actual.pad_bottom << '\n';
        }

        bool invalid_rejected = false;
        try {
            edge_video::make_letterbox_transform(0, 1080);
        } catch (const std::invalid_argument&) {
            invalid_rejected = true;
        }

        if (!invalid_rejected) {
            throw std::runtime_error("Invalid dimensions were accepted");
        }

        std::cout << "Invalid dimensions rejected\n";
        std::cout << "Letterbox geometry checks: passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Letterbox probe failed: " << error.what() << '\n';
        return 1;
    }
}