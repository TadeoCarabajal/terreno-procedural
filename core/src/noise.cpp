#include "tp/noise.h"

#include <cmath>
#include <utility>

namespace tp {

Pcg32::Pcg32(uint64_t seed, uint64_t stream) {
	inc_ = (stream << 1u) | 1u;
	next_u32();
	state_ += seed;
	next_u32();
}

uint32_t Pcg32::next_u32() {
	const uint64_t old = state_;
	state_ = old * 6364136223846793005ULL + inc_;
	const uint32_t xorshifted = static_cast<uint32_t>(((old >> 18u) ^ old) >> 27u);
	const uint32_t rot = static_cast<uint32_t>(old >> 59u);
	return (xorshifted >> rot) | (xorshifted << ((32u - rot) & 31u));
}

double Pcg32::next_double() {
	return next_u32() * (1.0 / 4294967296.0);
}

uint32_t Pcg32::next_below(uint32_t bound) {
	// Método sin sesgo de Lemire simplificado (rechazo).
	const uint32_t threshold = (0u - bound) % bound;
	for (;;) {
		const uint32_t r = next_u32();
		if (r >= threshold) {
			return r % bound;
		}
	}
}

namespace {

inline double fade(double t) { return t * t * t * (t * (t * 6.0 - 15.0) + 10.0); }
inline double lerp(double a, double b, double t) { return a + t * (b - a); }

inline double grad(uint8_t hash, double x, double y, double z) {
	const int h = hash & 15;
	const double u = h < 8 ? x : y;
	const double v = h < 4 ? y : (h == 12 || h == 14 ? x : z);
	return ((h & 1) ? -u : u) + ((h & 2) ? -v : v);
}

} // namespace

GradientNoise3D::GradientNoise3D(uint64_t seed) {
	std::array<uint8_t, 256> p{};
	for (int i = 0; i < 256; ++i) {
		p[i] = static_cast<uint8_t>(i);
	}
	Pcg32 rng(seed, 0x9e3779b97f4a7c15ULL);
	for (int i = 255; i > 0; --i) {
		const uint32_t j = rng.next_below(static_cast<uint32_t>(i + 1));
		std::swap(p[i], p[j]);
	}
	for (int i = 0; i < 512; ++i) {
		perm_[i] = p[i & 255];
	}
}

double GradientNoise3D::sample(const Vec3 &pt) const {
	const double fx = std::floor(pt.x);
	const double fy = std::floor(pt.y);
	const double fz = std::floor(pt.z);
	const int xi = static_cast<int>(fx) & 255;
	const int yi = static_cast<int>(fy) & 255;
	const int zi = static_cast<int>(fz) & 255;
	const double x = pt.x - fx;
	const double y = pt.y - fy;
	const double z = pt.z - fz;
	const double u = fade(x);
	const double v = fade(y);
	const double w = fade(z);

	const int a = perm_[xi] + yi;
	const int aa = perm_[a] + zi;
	const int ab = perm_[a + 1] + zi;
	const int b = perm_[xi + 1] + yi;
	const int ba = perm_[b] + zi;
	const int bb = perm_[b + 1] + zi;

	const double r = lerp(
			lerp(lerp(grad(perm_[aa], x, y, z), grad(perm_[ba], x - 1, y, z), u),
					lerp(grad(perm_[ab], x, y - 1, z), grad(perm_[bb], x - 1, y - 1, z), u), v),
			lerp(lerp(grad(perm_[aa + 1], x, y, z - 1), grad(perm_[ba + 1], x - 1, y, z - 1), u),
					lerp(grad(perm_[ab + 1], x, y - 1, z - 1), grad(perm_[bb + 1], x - 1, y - 1, z - 1), u), v),
			w);
	return r; // Perlin 3D queda en aprox. [-1, 1]
}

double GradientNoise3D::fbm(const Vec3 &p, int octaves, double lacunarity, double gain) const {
	double sum = 0.0;
	double amp = 1.0;
	double norm = 0.0;
	Vec3 q = p;
	for (int o = 0; o < octaves; ++o) {
		sum += amp * sample(q);
		norm += amp;
		amp *= gain;
		// Desplazamiento por octava para que los orígenes no coincidan.
		q = q * lacunarity + Vec3(17.13, -9.71, 5.37);
	}
	return norm > 0.0 ? sum / norm : 0.0;
}

double GradientNoise3D::ridged(const Vec3 &p, int octaves, double lacunarity, double gain) const {
	double sum = 0.0;
	double amp = 1.0;
	double norm = 0.0;
	Vec3 q = p;
	for (int o = 0; o < octaves; ++o) {
		const double r = 1.0 - std::abs(sample(q));
		sum += amp * r * r;
		norm += amp;
		amp *= gain;
		q = q * lacunarity + Vec3(-3.17, 11.3, 7.91);
	}
	return norm > 0.0 ? sum / norm : 0.0;
}

} // namespace tp
