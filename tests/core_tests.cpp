// Pruebas del núcleo sin framework externo. Se ejecutan con ctest.

#include "tp/climate.h"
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

void test_climate() {
	const tp::CubeSphere grid(48, 6371000.0);
	tp::DrainageParams params;
	params.seed = 5;
	params.iterations = 60;
	tp::DrainageSimulator sim(grid, params);
	sim.generate();
	tp::ClimateParams cp;
	cp.seed = params.seed;
	tp::ClimateSimulator climate(sim, cp);
	climate.generate();

	// Temperatura: baja con la latitud y con la altura (-6,5 °C/km).
	CHECK(std::abs(climate.base_temperature(0.0, 0.0) - cp.equator_temperature_c) < 1e-9);
	CHECK(std::abs(climate.base_temperature(1.5707963267948966, 0.0) - cp.pole_temperature_c) < 1e-9);
	CHECK(std::abs(climate.base_temperature(0.5, 0.0) - climate.base_temperature(0.5, 2000.0) - 13.0) < 1e-9);

	// Whittaker: casos claros.
	CHECK(tp::ClimateSimulator::classify(26.0, 3.0) == tp::Biome::TROPICAL_RAINFOREST);
	CHECK(tp::ClimateSimulator::classify(26.0, 0.1) == tp::Biome::HOT_DESERT);
	CHECK(tp::ClimateSimulator::classify(25.0, 1.0) == tp::Biome::SAVANNA);
	CHECK(tp::ClimateSimulator::classify(12.0, 1.2) == tp::Biome::TEMPERATE_FOREST);
	CHECK(tp::ClimateSimulator::classify(8.0, 0.5) == tp::Biome::TEMPERATE_GRASSLAND);
	CHECK(tp::ClimateSimulator::classify(0.0, 0.6) == tp::Biome::BOREAL_FOREST);
	CHECK(tp::ClimateSimulator::classify(-7.0, 0.3) == tp::Biome::TUNDRA);
	CHECK(tp::ClimateSimulator::classify(-20.0, 0.2) == tp::Biome::ICE_SHEET);

	const double pi = 3.14159265358979323846;
	double total_area = 0.0, rain = 0.0, runoff_land = 0.0, outflow = 0.0;
	double eq_t = 0.0, eq_n = 0.0, pole_t = 0.0, pole_n = 0.0;
	for (uint32_t c = 0; c < grid.cell_count(); ++c) {
		const double a = grid.area(c);
		total_area += a;
		rain += climate.precipitation(c) * a;
		CHECK(climate.precipitation(c) >= 0.0);
		CHECK(std::isfinite(climate.temperature(c)));
		CHECK(climate.wind(c).length() <= 1.0 + 1e-9);
		// El viento es tangente a la esfera.
		CHECK(std::abs(climate.wind(c).dot(grid.center(c))) < 1e-9);
		const double lat = std::asin(grid.center(c).y) * 180.0 / pi;
		if (sim.is_ocean(c)) {
			CHECK(climate.biome(c) == tp::Biome::OCEAN || climate.biome(c) == tp::Biome::SEA_ICE);
			if (std::abs(lat) < 10.0) {
				eq_t += climate.temperature(c);
				eq_n += 1.0;
			} else if (std::abs(lat) > 75.0) {
				pole_t += climate.temperature(c);
				pole_n += 1.0;
			}
			continue;
		}
		CHECK(climate.biome(c) != tp::Biome::OCEAN && climate.biome(c) != tp::Biome::SEA_ICE);
		CHECK(climate.evapotranspiration(c) >= 0.0);
		if (sim.lake_depth(c) <= 1.0) {
			// Fuera de los lagos la evapotranspiración no supera la lluvia.
			CHECK(climate.runoff(c) >= -1e-12);
			CHECK(climate.evapotranspiration(c) <= climate.precipitation(c) + 1e-12);
		}
		runoff_land += std::max(0.0, climate.runoff(c)) * a / tp::DrainageSimulator::SECONDS_PER_YEAR;
	}
	CHECK(eq_n > 0 && pole_n > 0 && eq_t / eq_n > pole_t / pole_n + 30.0);
	// La precipitación se escala a la media pedida.
	CHECK(std::abs(rain / total_area - cp.mean_precipitation_m_per_yr) < 1e-6);

	// Los caudales pasan a usar la escorrentía: lo que llega al mar no supera
	// la escorrentía positiva (los lagos áridos pueden perder agua).
	climate.apply_to_drainage(sim);
	for (uint32_t c = 0; c < grid.cell_count(); ++c) {
		if (!sim.is_ocean(c)) {
			CHECK(sim.discharge(c) >= 0.0);
			if (sim.is_ocean(sim.receiver(c))) {
				outflow += sim.discharge(c);
			}
		}
	}
	CHECK(outflow <= runoff_land * (1.0 + 1e-9));
	CHECK(outflow > 0.0);

	// Determinismo.
	tp::ClimateSimulator again(sim, cp);
	again.generate();
	CHECK(again.precipitations() == climate.precipitations());

	std::printf("clima: ecuador %.1f °C, polos %.1f °C, caudal al mar %.0f m3/s\n", eq_t / eq_n, pole_t / pole_n,
			outflow);
}

} // namespace

int main() {
	test_grid();
	test_noise_determinism();
	test_drainage();
	test_climate();
	if (failures) {
		std::printf("%d fallos\n", failures);
		return 1;
	}
	std::printf("Todas las pruebas pasaron\n");
	return 0;
}
