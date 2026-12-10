#ifndef SOURCE_MASTERSPECTRUM_H_
#define SOURCE_MASTERSPECTRUM_H_

// Alpaca master EQ analyzer: turns the last 512 mono samples into a smoothed spectrum line for
// the EQ graph. Runs on the UI thread (about 10 times a second while the EQ shows it), never in
// the audio path; the audio thread only copies samples into a ring.

#include <stdint.h>

constexpr int kSpectrumFft = 512;

// in: kSpectrumFft samples (-1..1), oldest first; overwritten.
// outDb: points values in dB (0 dB = full-scale sine), at log-spaced frequencies from 20 Hz to
// 20 kHz, tilted +3 dB/octave around 1 kHz so a typical mix reads roughly flat; smoothed against
// the previous call (quick rise, smooth fall; tuned for about 25 calls a second).
void masterSpectrumCompute(float* in, float sampleRate, float* outDb, int points);

#endif /* SOURCE_MASTERSPECTRUM_H_ */
