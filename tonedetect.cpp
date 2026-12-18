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

#include "tonedetect.h"
#include <cmath>
#include <utility>
#include <algorithm>
#include <cstring>
#include <cstdlib>

namespace tonedetect {

static const int N = 160;
static const double FS = 8000.0;
static const double PI = 3.14159265358979323846;

// Tone tables (AMBE+2 2450 tone frames)
static const float kKeypadLow[4] = {697.0f, 770.0f, 852.0f, 941.0f};
static const float kKeypadHigh[4] = {1209.0f, 1336.0f, 1477.0f, 1633.0f};
static const int kKeypadLowIndex[16] = {3, 0, 0, 0, 1, 1, 1, 2, 2, 2, 0, 1, 2, 3, 3, 3};
static const int kKeypadHighIndex[16] = {1, 0, 1, 2, 0, 1, 2, 0, 1, 2, 3, 3, 3, 3, 0, 2};
static const float kToneSetLow[4] = {606.0f, 672.0f, 743.0f, 820.0f};
static const float kToneSetHigh[4] = {1052.0f, 1162.0f, 1297.0f, 1430.0f};
static const int kToneSetIndex[16][2] = {
	{3, 1}, {0, 0}, {0, 1}, {0, 2}, {1, 0}, {1, 1}, {1, 2}, {2, 0},
	{2, 1}, {2, 2}, {0, 3}, {1, 3}, {2, 3}, {3, 3}, {3, 0}, {3, 2},
};
static const int kSingleFirst = 5, kSingleLast = 122;
static const double kLevelStep = 0x1.e353f8p-4;   // log2 amplitude per level code
static const double kLevelScale = 2737.0;         // amplitude of level 0

bool index_freqs(uint8_t index, float &a, float &b)
{
	b = 0;
	if(index >= kSingleFirst && index <= kSingleLast){ a = index * 31.25f; return true; }
	if((index & 0xf0) == 0x80){ int i = index & 0xf; a = kKeypadLow[kKeypadLowIndex[i]]; b = kKeypadHigh[kKeypadHighIndex[i]]; return true; }
	if((index & 0xf0) == 0x90){ int i = index & 0xf; a = kToneSetLow[kToneSetIndex[i][0]]; b = kToneSetHigh[kToneSetIndex[i][1]]; return true; }
	if(index == 0xa0){ a = 350; b = 440; return true; }
	if(index == 0xa1){ a = 425; return true; }
	if(index == 0xa2){ a = 480; b = 620; return true; }
	if(index == 0xa3){ a = 350; b = 490; return true; }
	return false;
}

float level_amplitude(uint8_t level)
{
	return (float)(kLevelScale * std::exp2(level * kLevelStep));
}

// ---------- least-squares sinusoid fitting ----------

// Fit x ~ sum_k (c_k cos(w_k n) + s_k sin(w_k n)); returns residual energy, amplitudes in amp[].
static double fit(const double *x, const double *f, int nf, double *amp)
{
	double B[4][N];
	for(int k = 0; k < nf; ++k){
		const double w = 2 * PI * f[k] / FS;
		for(int n = 0; n < N; ++n){ B[2*k][n] = std::cos(w * n); B[2*k+1][n] = std::sin(w * n); }
	}
	const int m = 2 * nf;
	double A[4][5];
	for(int i = 0; i < m; ++i){
		for(int j = 0; j < m; ++j){ double s = 0; for(int n = 0; n < N; ++n) s += B[i][n] * B[j][n]; A[i][j] = s; }
		double s = 0; for(int n = 0; n < N; ++n) s += B[i][n] * x[n]; A[i][m] = s;
	}
	for(int i = 0; i < m; ++i){ // Gauss-Jordan with partial pivoting
		int p = i; for(int r = i + 1; r < m; ++r) if(std::fabs(A[r][i]) > std::fabs(A[p][i])) p = r;
		if(std::fabs(A[p][i]) < 1e-9) return 1e300;
		if(p != i) for(int c = 0; c <= m; ++c) std::swap(A[i][c], A[p][c]);
		for(int r = 0; r < m; ++r){
			if(r == i) continue;
			const double q = A[r][i] / A[i][i];
			for(int c = i; c <= m; ++c) A[r][c] -= q * A[i][c];
		}
	}
	double coef[4];
	for(int i = 0; i < m; ++i) coef[i] = A[i][m] / A[i][i];
	double res = 0;
	for(int n = 0; n < N; ++n){
		double y = 0; for(int i = 0; i < m; ++i) y += coef[i] * B[i][n];
		const double d = x[n] - y; res += d * d;
	}
	for(int k = 0; k < nf; ++k) amp[k] = std::hypot(coef[2*k], coef[2*k+1]);
	return res;
}

// Strongest spectral peak (Hann window), 140..3880 Hz, ignoring +-exclude_hz around exclude_f.
static const int kGrid = 480;            // 140 Hz + k * 7.8125 Hz
static double g_cos[kGrid][N], g_sin[kGrid][N];
static bool g_tables = false;
static void init_tables()
{
	if(g_tables) return;
	for(int k = 0; k < kGrid; ++k){
		const double w = 2 * PI * (140.0 + k * 7.8125) / FS;
		for(int n = 0; n < N; ++n){
			const double h = 0.5 - 0.5 * std::cos(2 * PI * (n + 0.5) / N);
			g_cos[k][n] = h * std::cos(w * n);
			g_sin[k][n] = h * std::sin(w * n);
		}
	}
	g_tables = true;
}

static double peak(const double *x, double exclude_f = -1000, double exclude_hz = 0)
{
	init_tables();
	double best = 0, bf = 1000;
	for(int k = 0; k < kGrid; ++k){
		const double f = 140.0 + k * 7.8125;
		if(f > 3880) break;
		if(std::fabs(f - exclude_f) < exclude_hz) continue;
		double re = 0, im = 0;
		const double *c = g_cos[k], *sn = g_sin[k];
		for(int n = 0; n < N; ++n){ re += x[n] * c[n]; im += x[n] * sn[n]; }
		const double p = re * re + im * im;
		if(p > best){ best = p; bf = f; }
	}
	return bf;
}

// Refine frequency k of f[] by minimising the fit residual (ternary search).
static void refine(const double *x, double *f, int nf, int k, double span)
{
	double lo = f[k] - span, hi = f[k] + span, amp[2];
	for(int it = 0; it < 22; ++it){
		const double m1 = lo + (hi - lo) / 3, m2 = hi - (hi - lo) / 3;
		f[k] = m1; const double r1 = fit(x, f, nf, amp);
		f[k] = m2; const double r2 = fit(x, f, nf, amp);
		if(r1 < r2) hi = m2; else lo = m1;
	}
	f[k] = 0.5 * (lo + hi);
}

static bool near(double f, double t) { return std::fabs(f - t) <= t * 0.02; }

// Level code for a per-tone amplitude. Capped so the decoded peak stays below ~-1 dBFS
// (single: one sine; dual: two sines adding up), which keeps decoders out of their limiters.
static int level_code(double amp, bool dual)
{
	const int cap = dual ? 20 : 29;
	int l = (int)std::lround(std::log2(amp / kLevelScale) / kLevelStep);
	if(l < 0) l = 0;
	if(l > cap) l = cap;
	return l;
}

// Best explanation of one frame as tone(s). index < 0: not a clean tone.
struct Cand {
	int index = -1;
	double amp = 0;   // per-tone amplitude
	double fa = 0;    // estimated frequency (single tones)
	bool dual = false;
};

static const double kPure = 0.93;        // dual tones
static const double kPureSingle = 0.96;  // single tones (a voice's pitch can look like one)

static int pair_index(double lo, double hi)
{
	for(int i = 0; i < 16; ++i)
		if(near(lo, kKeypadLow[kKeypadLowIndex[i]]) && near(hi, kKeypadHigh[kKeypadHighIndex[i]])) return 0x80 + i;
	for(int i = 0; i < 16; ++i)
		if(near(lo, kToneSetLow[kToneSetIndex[i][0]]) && near(hi, kToneSetHigh[kToneSetIndex[i][1]])) return 0x90 + i;
	if(near(lo, 350) && near(hi, 440)) return 0xa0;
	if(near(lo, 480) && near(hi, 620)) return 0xa2;
	if(near(lo, 350) && near(hi, 490)) return 0xa3;
	return -1;
}

static Cand analyze_frame(const int16_t *pcm)
{
	Cand c;
	double x[N], mean = 0, e = 0;
	for(int n = 0; n < N; ++n) mean += pcm[n];
	mean /= N;
	for(int n = 0; n < N; ++n){ x[n] = pcm[n] - mean; e += x[n] * x[n]; }
	if(std::sqrt(e / N) < 700.0) return c;   // below ~ -33 dBFS

	// Quick test on the coarse peaks before the expensive refinement: true tones already
	// fit almost perfectly here, speech and noise don't.
	double f1[1] = { peak(x) }, a1[1];
	double p1 = 1.0 - fit(x, f1, 1, a1) / e;
	double res[N];
	{
		const double w = 2 * PI * f1[0] / FS;
		double cs = 0, sn = 0, cc = 0, ss = 0, csn = 0;
		for(int n = 0; n < N; ++n){ const double co = std::cos(w*n), si = std::sin(w*n); cs += co*x[n]; sn += si*x[n]; cc += co*co; ss += si*si; csn += co*si; }
		const double det = cc * ss - csn * csn;
		const double k1 = (cs * ss - sn * csn) / det, k2 = (sn * cc - cs * csn) / det;
		for(int n = 0; n < N; ++n) res[n] = x[n] - k1 * std::cos(w*n) - k2 * std::sin(w*n);
	}
	double f2[2] = { f1[0], peak(res, f1[0], 110.0) }, amp[2];
	double p2 = 1.0 - fit(x, f2, 2, amp) / e;
	if(p1 < 0.80 && p2 < 0.80) return c;

	refine(x, f1, 1, 0, 12.0);
	p1 = 1.0 - fit(x, f1, 1, a1) / e;
	if(p1 >= kPureSingle){
		// Voices always carry a 2nd harmonic (~15-20 dB down); a tone, even a clipped
		// one, has next to none (< -45 dB). Reject anything with a real 2nd harmonic.
		if(2.0 * f1[0] < 3900.0){
			double fh[2] = { f1[0], 2.0 * f1[0] }, ah[2];
			fit(x, fh, 2, ah);
			if(ah[1] > ah[0] * 0.0316) return c;   // > -30 dB
		}
		c.index = (int)std::lround(f1[0] / 31.25);
		if(c.index < kSingleFirst || c.index > kSingleLast){ c.index = -1; return c; }
		c.amp = a1[0];
		c.fa = f1[0];
		return c;
	}
	for(int round = 0; round < 2; ++round){ refine(x, f2, 2, 1, 12.0); refine(x, f2, 2, 0, 8.0); }
	p2 = 1.0 - fit(x, f2, 2, amp) / e;
	if(p2 >= kPure){
		const int idx = pair_index(std::fmin(f2[0], f2[1]), std::fmax(f2[0], f2[1]));
		if(idx >= 0){
			c.index = idx;
			c.amp = 0.5 * (amp[0] + amp[1]);
			c.dual = true;
		}
	}
	return c;
}

std::vector<Result> plan(const int16_t *pcm, size_t samples)
{
	const size_t nf = samples / N;
	std::vector<Cand> cand(nf);
	for(size_t k = 0; k < nf; ++k) cand[k] = analyze_frame(pcm + k * N);

	// Merge neighbouring single-tone estimates that wobble by one 31.25 Hz step.
	for(size_t k = 1; k < nf; ++k){
		Cand &a = cand[k - 1], &b = cand[k];
		if(a.index >= 0 && b.index >= 0 && !a.dual && !b.dual && std::abs(a.index - b.index) == 1 && std::fabs(a.fa - b.fa) < 20.0)
			b.index = a.index;
	}

	// Runs of the same tone; keep runs of >= 3 frames.
	std::vector<int> idx(nf, -1);
	std::vector<uint8_t> lvl(nf, 0);
	size_t k = 0;
	while(k < nf){
		if(cand[k].index < 0){ ++k; continue; }
		size_t e = k;
		while(e + 1 < nf && cand[e + 1].index == cand[k].index) ++e;
		const size_t len = e - k + 1;
		bool keep;
		if(cand[k].dual){
			keep = len >= 3;                       // DTMF digits can be short
		}
		else{
			// A real tone holds its pitch (within ~0.1 Hz) and its level; a voice, even a flat
			// synthetic one, drifts in pitch and swells and fades with every syllable.
			// Judge the middle of the run so fade-in/fade-out frames don't count against it.
			const size_t m0 = k + (len > 6 ? 1 : 0), m1 = e - (len > 6 ? 1 : 0);
			double lo = 1e9, hi = -1e9, alo = 1e18, ahi = 0;
			for(size_t j = m0; j <= m1; ++j){
				lo = std::fmin(lo, cand[j].fa); hi = std::fmax(hi, cand[j].fa);
				alo = std::fmin(alo, cand[j].amp); ahi = std::fmax(ahi, cand[j].amp);
			}
			const double level_spread_db = 20.0 * std::log10(ahi / std::fmax(alo, 1.0));
			keep = len >= 5 && (hi - lo) <= 1.5 && level_spread_db <= 3.0;
		}
		if(keep){
			// one flat level for the run: median amplitude
			std::vector<double> a;
			for(size_t j = k; j <= e; ++j) a.push_back(cand[j].amp);
			std::nth_element(a.begin(), a.begin() + a.size() / 2, a.end());
			const uint8_t l = (uint8_t)level_code(a[a.size() / 2], cand[k].dual);
			for(size_t j = k; j <= e; ++j){ idx[j] = cand[k].index; lvl[j] = l; }
		}
		k = e + 1;
	}

	// Bridge 1-2 frame gaps between two kept runs (tone switching) with the earlier tone.
	for(size_t j = 1; j + 1 < nf; ++j){
		if(idx[j] >= 0 || idx[j - 1] < 0) continue;
		size_t g = j;
		while(g < nf && idx[g] < 0 && g - j < 3) ++g;
		if(g < nf && idx[g] >= 0 && g - j <= 2){
			for(size_t q = j; q < g; ++q){ idx[q] = idx[j - 1]; lvl[q] = lvl[j - 1]; }
			j = g;
		}
	}

	std::vector<Result> out(nf);
	for(size_t j = 0; j < nf; ++j){
		if(idx[j] < 0) continue;
		Result &r = out[j];
		r.tone = true;
		r.index = (uint8_t)idx[j];
		r.level = lvl[j];
		float fa, fb;
		index_freqs(r.index, fa, fb);
		r.freq_a = fa;
		r.freq_b = fb;
	}
	return out;
}

// ---------- frame bits ----------
// bits 0..7: all ones; bits 12..43: the 8-bit tone index four times (MSB first);
// level (5 bits): bit4 = b8, bit3 = b9, bit2 = b10, bit1 = b11, bit0 = b44; bits 45..48: zero.

void build_bits(uint8_t index, uint8_t level, uint8_t *b)
{
	memset(b, 0, 49);
	for(int k = 0; k < 8; ++k) b[k] = 1;
	if(level > 31) level = 31;
	b[8]  = (level >> 4) & 1;
	b[9]  = (level >> 3) & 1;
	b[10] = (level >> 2) & 1;
	b[11] = (level >> 1) & 1;
	b[44] = level & 1;
	for(int j = 0; j < 4; ++j){
		for(int k = 0; k < 8; ++k){
			b[12 + 8 * j + k] = (index >> (7 - k)) & 1;
		}
	}
}

bool parse_bits(const uint8_t *b, uint8_t &index, uint8_t &level)
{
	for(int k = 0; k < 8; ++k) if(!b[k]) return false;
	int copies[4];
	for(int j = 0; j < 4; ++j){
		int v = 0;
		for(int k = 0; k < 8; ++k) v = (v << 1) | (b[12 + 8 * j + k] & 1);
		copies[j] = v;
	}
	if(copies[0] != copies[1] || copies[0] != copies[2] || copies[0] != copies[3]) return false;
	float fa, fb;
	if(!index_freqs((uint8_t)copies[0], fa, fb)) return false;
	index = (uint8_t)copies[0];
	level = (uint8_t)((b[8] << 4) | (b[9] << 3) | (b[10] << 2) | (b[11] << 1) | b[44]);
	return true;
}

void Synth::render(uint8_t index, uint8_t level, int16_t *pcm)
{
	float fa, fb;
	if(!index_freqs(index, fa, fb)){
		memset(pcm, 0, N * sizeof(int16_t));
		return;
	}
	double a = level_amplitude(level);
	if(index == 0xa1) a *= std::sqrt(2.0); // 425 Hz single tone at the level of two
	const double i1 = 2 * PI * fa / FS, i2 = 2 * PI * fb / FS;
	for(int n = 0; n < N; ++n){
		double v = std::cos(m_ph1);
		if(fb > 0) v += std::cos(m_ph2);
		v *= a;
		if(v > 32767) v = 32767;
		if(v < -32768) v = -32768;
		pcm[n] = (int16_t)std::lround(v);
		m_ph1 = std::fmod(m_ph1 + i1, 2 * PI);
		m_ph2 = std::fmod(m_ph2 + i2, 2 * PI);
	}
}

}
