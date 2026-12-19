// Pruebas del núcleo sin framework externo. Se ejecutan con ctest.

#include "tp/cube_sphere.h"
#include "tp/drainage.h"
#include "tp/noise.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int failures = 0;

#define CHECK(cond)                                                          \
	do {                                                                     \
		if (!(cond)) {                                                       \
			std::printf("FALLO %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
			++failures;                                                      \
		}                                                                    \
	} while (0)

void test_grid() {
	const tp::CubeSphere grid(32, 6371000.0);
	const double pi = 3.14159265358979323846;
	double total = 0.0;
	double min_a = 1e300, max_a = 0.0;
	for (uint32_t c = 0; c < grid.cell_count(); ++c) {
		total += grid.area(c);
		min_a = std::min(min_a, grid.area(c));
		max_a = std::max(max_a, grid.area(c));
		CHECK(grid.locate(grid.center(c)) == c);
		const auto &nb = grid.neighbors(c);
		CHECK(nb.count >= 7); // 7 solo en las 8 esquinas del cubo
		for (uint8_t k = 0; k < nb.count; ++k) {
			// Vecindad simétrica.
			const auto &back = grid.neighbors(nb.cell[k]);
			bool found = false;
			for (uint8_t j = 0; j < back.count; ++j) {
				found |= back.cell[j] == c;
			}
			CHECK(found);
		}
	}
	const double expected = 4.0 * pi * 6371000.0 * 6371000.0;
	CHECK(std::abs(total - expected) / expected < 1e-9);
	// La deformación tangente mantiene las celdas parecidas en tamaño.
	CHECK(max_a / min_a < 1.5);
	std::printf("grilla: área total ok, relación de áreas max/min %.3f\n", max_a / min_a);
}

void test_noise_determinism() {
	const tp::GradientNoise3D a(42), b(42), c(43);
	const tp::Vec3 p(0.3, -1.2, 2.7);
	CHECK(a.fbm(p, 5) == b.fbm(p, 5));
	CHECK(a.fbm(p, 5) != c.fbm(p, 5));
}

void test_drainage() {
	const tp::CubeSphere grid(48, 6371000.0);
	tp::DrainageParams params;
	params.seed = 7;
	params.iterations = 60;
	tp::DrainageSimulator sim(grid, params);
	sim.generate();

	uint32_t land = 0;
	for (uint32_t c = 0; c < grid.cell_count(); ++c) {
		if (sim.is_ocean(c)) {
			CHECK(sim.receiver(c) == tp::DrainageSimulator::NO_CELL);
			continue;
		}
		++land;
		// Toda celda de tierra llega al océano bajando estrictamente
		// sobre la superficie rellenada (sin depresiones ni ciclos).
		uint32_t cur = c;
		int steps = 0;
		while (!sim.is_ocean(cur) && steps <= static_cast<int>(grid.cell_count())) {
			const uint32_t r = sim.receiver(cur);
			CHECK(r != tp::DrainageSimulator::NO_CELL);
			if (r == tp::DrainageSimulator::NO_CELL) {
				break;
			}
			const double hr = sim.is_ocean(r) ? 0.0 : sim.surface(r);
			CHECK(hr < sim.surface(cur));
			cur = r;
			++steps;
		}
		CHECK(sim.is_ocean(cur));
		CHECK(sim.discharge(c) > 0.0);
		CHECK(sim.basin(c) != tp::DrainageSimulator::NO_CELL);
	}
	const double ocean_frac = 1.0 - static_cast<double>(land) / grid.cell_count();
	CHECK(ocean_frac > 0.5 && ocean_frac < 0.7);
	CHECK(sim.max_height() > 200.0);

	// Conservación: el caudal que llega al mar es igual a la lluvia sobre la tierra.
	double rain = 0.0, outflow = 0.0;
	for (uint32_t c = 0; c < grid.cell_count(); ++c) {
		if (sim.is_ocean(c)) {
			continue;
		}
		rain += grid.area(c) / tp::DrainageSimulator::SECONDS_PER_YEAR;
		if (sim.is_ocean(sim.receiver(c))) {
			outflow += sim.discharge(c);
		}
	}
	CHECK(std::abs(rain - outflow) / rain < 1e-9);

	// Determinismo: misma semilla, mismo planeta.
	tp::DrainageSimulator again(grid, params);
	again.generate();
	CHECK(again.heights() == sim.heights());

	std::printf("drenaje: océano %.1f%%, altura máxima %.0f m\n", 100.0 * ocean_frac, sim.max_height());
}

} // namespace

int main() {
	test_grid();
	test_noise_determinism();
	test_drainage();
	if (failures) {
		std::printf("%d fallos\n", failures);
		return 1;
	}
	std::printf("Todas las pruebas pasaron\n");
	return 0;
}
