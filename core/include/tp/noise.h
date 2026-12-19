#pragma once

// Generador aleatorio y ruido 3D deterministas: la misma semilla produce
// el mismo planeta en cualquier plataforma (no se usa std::rand ni
// distribuciones de la biblioteca estándar, cuyo resultado varía entre
// implementaciones).

#include "tp/vec3.h"

#include <array>
#include <cstdint>

namespace tp {

// PCG32 (O'Neill). Pequeño, rápido y con buena calidad estadística.
class Pcg32 {
public:
	explicit Pcg32(uint64_t seed, uint64_t stream = 0x5851f42d4c957f2dULL);

	uint32_t next_u32();
	double next_double(); // [0, 1)
	uint32_t next_below(uint32_t bound); // [0, bound)

private:
	uint64_t state_ = 0;
	uint64_t inc_ = 0;
};

// Ruido de gradiente 3D (Perlin mejorado) con permutación sembrada.
// Se evalúa sobre puntos 3D de la esfera para evitar costuras y
// distorsión en los polos.
class GradientNoise3D {
public:
	explicit GradientNoise3D(uint64_t seed);

	double sample(const Vec3 &p) const; // aprox. [-1, 1]

	// Ruido fractal (fBm) normalizado a aprox. [-1, 1].
	double fbm(const Vec3 &p, int octaves, double lacunarity = 2.0, double gain = 0.5) const;

	// Ruido "ridged": crestas afiladas, útil para cordilleras. Rango [0, 1].
	double ridged(const Vec3 &p, int octaves, double lacunarity = 2.0, double gain = 0.5) const;

private:
	std::array<uint8_t, 512> perm_{};
};

} // namespace tp
