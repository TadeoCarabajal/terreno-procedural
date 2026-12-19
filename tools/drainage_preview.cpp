// Herramienta de consola: genera un planeta (relieve y clima) y guarda los
// mapas de depuración en PNG, sin necesidad de abrir Godot.
//
// Uso: drainage_preview [--seed N] [--res N] [--iters N] [--width N] [--river m3/s] [--out carpeta]

#include "png_writer.h"
#include "tp/climate.h"
#include "tp/cube_sphere.h"
#include "tp/drainage.h"
#include "tp/maps.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

int main(int argc, char **argv) {
	tp::DrainageParams params;
	int resolution = 128;
	int width = 1024;
	std::string out = ".";
	double river_m3s = 1000.0;

	for (int i = 1; i + 1 < argc; i += 2) {
		const char *k = argv[i];
		const char *v = argv[i + 1];
		if (!std::strcmp(k, "--seed")) {
			params.seed = std::strtoull(v, nullptr, 10);
		} else if (!std::strcmp(k, "--res")) {
			resolution = std::atoi(v);
		} else if (!std::strcmp(k, "--iters")) {
			params.iterations = std::atoi(v);
		} else if (!std::strcmp(k, "--width")) {
			width = std::atoi(v);
		} else if (!std::strcmp(k, "--river")) {
			river_m3s = std::atof(v);
		} else if (!std::strcmp(k, "--out")) {
			out = v;
		} else {
			std::fprintf(stderr, "Argumento desconocido: %s\n", k);
			return 1;
		}
	}

	using clock = std::chrono::steady_clock;
	const auto t0 = clock::now();
	const tp::CubeSphere grid(resolution, 6371000.0);
	const auto t1 = clock::now();
	tp::DrainageSimulator sim(grid, params);
	sim.generate([](int it, int total) {
		if (it % 25 == 0 || it == total) {
			std::printf("  iteración %d/%d\n", it, total);
		}
	});
	const auto t2 = clock::now();
	tp::ClimateParams climate_params;
	climate_params.seed = params.seed;
	tp::ClimateSimulator climate(sim, climate_params);
	climate.generate();
	climate.apply_to_drainage(sim);
	const auto t3 = clock::now();

	const auto ms = [](auto a, auto b) {
		return std::chrono::duration<double, std::milli>(b - a).count();
	};
	uint32_t land = 0, lakes = 0, rivers = 0, mouths = 0;
	for (uint32_t c = 0; c < grid.cell_count(); ++c) {
		if (sim.is_ocean(c)) {
			continue;
		}
		++land;
		lakes += sim.lake_depth(c) > 1.0 ? 1 : 0;
		rivers += sim.discharge(c) >= river_m3s ? 1 : 0;
		const uint32_t r = sim.receiver(c);
		mouths += (r != tp::DrainageSimulator::NO_CELL && sim.is_ocean(r) && sim.discharge(c) >= river_m3s) ? 1 : 0;
	}
	std::printf("Celdas: %u (%d por lado), grilla %.0f ms, relieve %.0f ms, clima %.0f ms\n", grid.cell_count(),
			resolution, ms(t0, t1), ms(t1, t2), ms(t2, t3));
	std::printf("Tierra: %.1f%%, altura máxima: %.0f m\n", 100.0 * land / grid.cell_count(), sim.max_height());
	std::printf("Celdas de lago: %u, celdas de río (>= %.0f m3/s): %u, desembocaduras: %u\n", lakes, river_m3s, rivers,
			mouths);

	double land_area = 0.0, temp_sum = 0.0, rain_sum = 0.0, runoff_sum = 0.0;
	double biome_area[static_cast<int>(tp::Biome::COUNT)] = {};
	for (uint32_t c = 0; c < grid.cell_count(); ++c) {
		biome_area[static_cast<int>(climate.biome(c))] += grid.area(c);
		if (sim.is_ocean(c)) {
			continue;
		}
		const double a = grid.area(c);
		land_area += a;
		temp_sum += climate.temperature(c) * a;
		rain_sum += climate.precipitation(c) * a;
		runoff_sum += climate.runoff(c) * a;
	}
	std::printf("Tierra: temperatura media %.1f °C, precipitación media %.0f mm, escorrentía media %.0f mm\n",
			temp_sum / land_area, 1000.0 * rain_sum / land_area, 1000.0 * runoff_sum / land_area);
	for (int b = 0; b < static_cast<int>(tp::Biome::COUNT); ++b) {
		const bool water = b <= static_cast<int>(tp::Biome::LAKE);
		std::printf("  %-28s %5.1f%% %s\n", tp::biome_name(static_cast<tp::Biome>(b)),
				100.0 * biome_area[b] / (water ? 4.0 * 3.14159265358979 * grid.radius() * grid.radius() : land_area),
				water ? "del planeta" : "de la tierra");
	}

	const int height = width / 2;
	const char *names[] = { "relieve", "caudal", "cuencas", "levantamiento", "temperatura", "precipitacion", "biomas" };
	for (int m = 0; m < 7; ++m) {
		const auto rgb = tp::render_map_rgb(sim, &climate, width, height, static_cast<tp::MapMode>(m), river_m3s);
		const std::string path = out + "/" + names[m] + ".png";
		if (!tp_tools::write_png_rgb(path, width, height, rgb)) {
			std::fprintf(stderr, "No se pudo escribir %s\n", path.c_str());
			return 1;
		}
		std::printf("Escrito %s\n", path.c_str());
	}
	return 0;
}
