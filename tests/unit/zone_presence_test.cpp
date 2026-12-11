#include "edge_video/events/zone_presence.hpp"

#include <exception>
#include <iostream>
#include <stdexcept>

namespace {

void expect(
    const std::vector<edge_video::ZoneTransition>& actual,
    const std::vector<edge_video::ZoneTransition>& expected)
{
    if (actual != expected) {
        throw std::runtime_error("Unexpected zone transitions");
    }
}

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
        using Observation = edge_video::ZoneObservation;
        using Transition = edge_video::ZoneTransition;

        edge_video::ZonePresence presence;

        expect(
            presence.update(Observation::Inside, 0.0),
            {Transition::Entered});

        expect(presence.update(Observation::Inside, 0.5), {});
        expect(presence.update(Observation::Missing, 0.75), {});
        require(presence.active(), "Short missing gap ended presence");

        // The gap does not count toward dwell time.
        expect(presence.update(Observation::Inside, 1.0), {});
        expect(presence.update(Observation::Inside, 1.25), {});

        expect(
            presence.update(Observation::Inside, 1.5),
            {Transition::DwellReached});

        expect(presence.update(Observation::Inside, 1.75), {});

        expect(
            presence.update(Observation::Outside, 2.0),
            {Transition::Left});
        require(!presence.active(), "Outside did not end presence");

        expect(
            presence.update(Observation::Inside, 2.25),
            {Transition::Entered});

        expect(presence.update(Observation::Missing, 2.5), {});

        expect(
            presence.update(Observation::Missing, 3.25),
            {Transition::Lost});
        require(!presence.active(), "Timeout did not end presence");

        expect(
            presence.update(Observation::Inside, 3.5),
            {Transition::Entered});

        expect(presence.finish(), {Transition::StreamEnded});
        expect(presence.finish(), {});

        bool rejected = false;
        try {
            presence.update(Observation::Inside, 4.0);
        } catch (const std::logic_error&) {
            rejected = true;
        }
        require(rejected, "Update after finish was accepted");

        // A return at the timeout boundary starts a new presence.
        edge_video::ZonePresence late_return;

        expect(
            late_return.update(Observation::Inside, 0.0),
            {Transition::Entered});
        expect(late_return.update(Observation::Missing, 0.5), {});
        expect(
            late_return.update(Observation::Inside, 1.0),
            {Transition::Lost, Transition::Entered});

        // Invalid time must not change state.
        edge_video::ZonePresence time_check;
        expect(time_check.update(Observation::Outside, 0.0), {});

        rejected = false;
        try {
            time_check.update(Observation::Inside, 0.0);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        require(rejected, "Repeated media time was accepted");

        expect(
            time_check.update(Observation::Inside, 0.5),
            {Transition::Entered});

        std::cout << "Zone presence checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}