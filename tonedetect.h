/*
	DroidStar Dispatch - AMBE+2 tone frames for dispatch tones
	Copyright (C) 2026 DroidStar Dispatch contributors

	This program is free software: you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation, either version 3 of the License, or
	(at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with this program.  If not, see <https://www.gnu.org/licenses/>.
*/

#ifndef TONEDETECT_H
#define TONEDETECT_H

#include <cstdint>

// AMBE+2 (2450 bps, DMR) can carry tones as "tone frames": the exact frequency
// (single tones in 31.25 Hz steps, or a DTMF / tone-set / call-progress pair) plus
// a level. Radios synthesise these as clean sine waves, which is how DMR radios send
// alert and keypad tones. Speech-model encoding of a tone instead warbles and pumps.
//
// Plain C++ (no Qt) so it can be unit tested on its own.
namespace tonedetect {

struct Result {
	bool tone = false;   // true: send a tone frame
	uint8_t index = 0;   // AMBE+2 tone index (5..122 single = index*31.25 Hz, 0x80.. keypad, 0x90.. tone set, 0xa0.. progress)
	uint8_t level = 0;   // 0..31
	float freq_a = 0;    // Hz (for logging)
	float freq_b = 0;    // Hz, 0 for a single tone
};

class Detector {
public:
	// Analyse one 20 ms frame (160 samples, 8 kHz).
	Result analyze(const int16_t *pcm);
	void reset() { m_prev_index = -1; }
private:
	int m_prev_index = -1;
	uint8_t m_prev_level = 0;
};

// Build the 49-bit frame (one bit per byte, frame bit 0 first; the order the
// AMBE+2 2450 FEC packing and mbelib's ambe_d use).
void build_bits(uint8_t index, uint8_t level, uint8_t *bits49);

// Recognise a tone frame in 49 bits. Returns false for anything else.
bool parse_bits(const uint8_t *bits49, uint8_t &index, uint8_t &level);

// Frequencies for a tone index; returns false for an unknown/silent index.
bool index_freqs(uint8_t index, float &freq_a, float &freq_b);

// Synthesiser for decoders without tone-frame support (phase continuous).
class Synth {
public:
	void render(uint8_t index, uint8_t level, int16_t *pcm160);
	void reset() { m_ph1 = m_ph2 = 0; }
private:
	double m_ph1 = 0, m_ph2 = 0;
};

// Per-tone peak amplitude (int16 units) a decoder produces for a level code.
float level_amplitude(uint8_t level);

}

#endif
