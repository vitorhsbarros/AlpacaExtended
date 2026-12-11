// Host test for core/synth/SynthActivity.h (idle synth parts skip rendering).
#include "SynthActivity.h"
#include <cstdio>
#include <cstdlib>

SynthActivity synthActivity;
static int failures = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failures++; } } while (0)

// Run n blocks of a part producing silent/non-silent output; returns how many were skipped.
static int run(int part, int n, bool silent)
{
    int skipped = 0;
    for (int i = 0; i < n; i++)
    {
        if (synthActivity.canSkip(part)) skipped++;
        else synthActivity.rendered(part, silent);
    }
    return skipped;
}

int main()
{
    const int N = SynthActivity::kSleepAfterBlocks;
    // Fresh part producing silence sleeps after N blocks.
    CHECK(run(0, N, true) == 0);
    CHECK(run(0, 10, true) == 10);
    // A note-on wakes it on the very next block; held note never sleeps even if silent.
    synthActivity.noteOn(0, 60);
    CHECK(run(0, 3 * N, true) == 0);
    // Release: tail keeps sounding -> no sleep; then silence -> sleep after N.
    synthActivity.noteOff(0, 60);
    CHECK(run(0, 2 * N, false) == 0);
    CHECK(run(0, N, true) == 0);
    CHECK(run(0, 5, true) == 5);
    // Sustain pedal holds it awake.
    synthActivity.controlChange(0, 64, 127);
    CHECK(run(0, 2 * N, true) == 0);
    synthActivity.controlChange(0, 64, 0);
    CHECK(run(0, N, true) == 0);
    CHECK(run(0, 1, true) == 1);
    // All notes off clears stuck notes.
    synthActivity.noteOn(0, 61);
    synthActivity.noteOn(0, 127);
    CHECK(run(0, 2 * N, true) == 0);
    synthActivity.controlChange(0, 123, 0);
    CHECK(run(0, N, true) == 0);
    CHECK(run(0, 1, true) == 1);
    // A poke (patch edit) keeps it rendering another N blocks.
    synthActivity.poke(0);
    CHECK(run(0, N, true) == 0);
    CHECK(run(0, 1, true) == 1);
    // Velocity-0 note-on counts as note-off (via MidiAdapter); parts are independent.
    synthActivity.noteOn(1, 40);
    CHECK(run(1, 2 * N, true) == 0);
    CHECK(run(0, 1, true) == 1);
    synthActivity.noteOff(1, 40);
    CHECK(run(1, N, true) == 0);
    CHECK(run(1, 1, true) == 1);
    // A self-oscillating / drone patch with no notes never sleeps.
    synthActivity.poke(2);
    CHECK(run(2, 5 * N, false) == 0);
    // Out-of-range part/notes are ignored.
    synthActivity.noteOn(9, 60);
    synthActivity.noteOn(0, 200);
    CHECK(run(0, 1, true) == 1); // ignored calls do not wake part 0
    printf(failures ? "%d failures\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
