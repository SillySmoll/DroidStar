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
#include <vector>

// AMBE+2 (2450 bps, DMR) can carry tones as "tone frames": the exact frequency
// (single tones in 31.25 Hz steps, or a DTMF / tone-set / call-progress pair) plus
// a level. Radios synthesise these as clean sine waves, which is how DMR radios send
// alert and keypad tones. Speech-model encoding of a tone instead warbles and pumps.
//
// Plain C++ (no Qt) so it can be unit tested on its own.
namespace tonedetect {

// Look-ahead of the IMBE-based AMBE+2 speech encoder, in 20 ms frames (measured).
const int kToneFrameDelay = 3;

struct Result {
	bool tone = false;   // true: send a tone frame
	uint8_t index = 0;   // AMBE+2 tone index (5..122 single = index*31.25 Hz, 0x80.. keypad, 0x90.. tone set, 0xa0.. progress)
	uint8_t level = 0;   // 0..31
	float freq_a = 0;    // Hz (for logging)
	float freq_b = 0;    // Hz, 0 for a single tone
};

// Plan a whole buffer of 8 kHz audio in 20 ms frames (frame k = samples 160k..160k+159).
// Looks at the full clip, so a frame is only sent as a tone if it belongs to a steady run
// (>= 3 frames, >= 93 % of the frame's energy in the tone(s)); 1-2 frame gaps between tone
// runs (a warble switching tone) are bridged, and each run gets one flat level.
// Voice, music and noise stay as speech frames.
std::vector<Result> plan(const int16_t *pcm, size_t samples);

// Packs a Result into 32 bits for lock-free hand-over (0 = speech frame) and back.
inline uint32_t pack(const Result &r) { return r.tone ? (0x80000000u | ((uint32_t)r.index << 8) | r.level) : 0u; }
inline bool unpack(uint32_t v, uint8_t &index, uint8_t &level) { index = (uint8_t)(v >> 8); level = (uint8_t)v; return (v & 0x80000000u) != 0; }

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
