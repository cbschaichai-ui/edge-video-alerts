#include <exception>
#include <iomanip>
#include <iostream>
#include <stdexcept>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>

int main(int argc, char* argv[])
{
    if (argc != 3) {
        std::cerr << "Usage: " << argv[0]
                  << " <reference_png> <candidate_png>\n";
        return 2;
    }

    try {
        const cv::Mat reference =
            cv::imread(argv[1], cv::IMREAD_UNCHANGED);

        const cv::Mat candidate =
            cv::imread(argv[2], cv::IMREAD_UNCHANGED);

        if (reference.empty()) {
            throw std::runtime_error("Cannot read reference image");
        }

        if (candidate.empty()) {
            throw std::runtime_error("Cannot read candidate image");
        }

        if (reference.size() != candidate.size() ||
            reference.type() != candidate.type()) {
            throw std::runtime_error("Image sizes or types differ");
        }

        if (reference.type() != CV_8UC3) {
            throw std::runtime_error("Expected 8-bit three-channel images");
        }

        cv::Mat difference;
        cv::absdiff(reference, candidate, difference);

        const cv::Scalar channel_mae = cv::mean(difference);

        const double overall_mae =
            (channel_mae[0] + channel_mae[1] + channel_mae[2]) / 3.0;

        const double max_error =
            cv::norm(reference, candidate, cv::NORM_INF);

        const bool identical = max_error == 0.0;

        std::cout << std::fixed << std::setprecision(6);

        std::cout << "Reference: " << argv[1] << '\n';
        std::cout << "Candidate: " << argv[2] << '\n';

        std::cout << "Size: "
                  << reference.cols << 'x' << reference.rows << '\n';

        std::cout << "MAE B/G/R: "
                  << channel_mae[0] << '/'
                  << channel_mae[1] << '/'
                  << channel_mae[2] << '\n';

        std::cout << "Overall MAE: " << overall_mae << '\n';
        std::cout << "Max abs channel error: " << max_error << '\n';

        std::cout << "Identical pixels: "
                  << (identical ? "yes" : "no") << '\n';

        return identical ? 0 : 3;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}