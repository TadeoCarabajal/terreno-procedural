#pragma once

// Grilla "cube-sphere": un cubo de 6 caras, cada una dividida en N x N celdas,
// proyectado sobre la esfera. Se usa para la simulación macro (drenaje, clima,
// biomas). Se aplica la deformación tangente para que las celdas tengan un
// tamaño mucho más parejo que en una proyección gnomónica simple.
//
// Índice de celda: face * N * N + j * N + i.

#include "tp/vec3.h"

#include <array>
#include <cstdint>
#include <vector>

namespace tp {

class CubeSphere {
public:
	static constexpr int FACE_COUNT = 6;
	static constexpr int MAX_NEIGHBORS = 8;

	struct Neighbors {
		std::array<uint32_t, MAX_NEIGHBORS> cell{};
		std::array<double, MAX_NEIGHBORS> distance{}; // en metros, sobre la superficie
		uint8_t count = 0;
	};

	// resolution: celdas por lado de cada cara. radius_m: radio del planeta en metros.
	CubeSphere(int resolution, double radius_m);

	int resolution() const { return n_; }
	double radius() const { return radius_; }
	uint32_t cell_count() const { return static_cast<uint32_t>(centers_.size()); }

	const Vec3 &center(uint32_t cell) const { return centers_[cell]; } // esfera unitaria
	double area(uint32_t cell) const { return areas_[cell]; } // m²
	const Neighbors &neighbors(uint32_t cell) const { return neighbors_[cell]; }

	// Celda que contiene la dirección dada (no hace falta normalizar).
	uint32_t locate(const Vec3 &direction) const;

	uint32_t index(int face, int i, int j) const {
		return static_cast<uint32_t>(face * n_ * n_ + j * n_ + i);
	}

	// Cara y coordenadas de grilla continuas s, t en [-1, 1] de una dirección
	// (no hace falta normalizar). Inversa de face_point().
	static void face_coords(const Vec3 &direction, int &face, double &s, double &t);

	// Dirección (esfera unitaria) para una cara y coordenadas de grilla
	// continuas s, t en [-1, 1] (pueden salir un poco del rango).
	static Vec3 face_point(int face, double s, double t);

private:
	void build_neighbors();

	int n_;
	double radius_;
	std::vector<Vec3> centers_;
	std::vector<double> areas_;
	std::vector<Neighbors> neighbors_;
};

} // namespace tp
