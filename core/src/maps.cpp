#include "tp/maps.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace tp {

namespace {

constexpr double PI = 3.14159265358979323846;

struct Rgb {
	double r, g, b;
};

Rgb mix(const Rgb &a, const Rgb &b, double t) {
	t = std::clamp(t, 0.0, 1.0);
	return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t };
}

Rgb gradient(const std::array<std::pair<double, Rgb>, 6> &stops, double v) {
	if (v <= stops.front().first) {
		return stops.front().second;
	}
	for (size_t i = 1; i < stops.size(); ++i) {
		if (v <= stops[i].first) {
			const double t = (v - stops[i - 1].first) / (stops[i].first - stops[i - 1].first);
			return mix(stops[i - 1].second, stops[i].second, t);
		}
	}
	return stops.back().second;
}

Rgb land_color(double h) {
	static const std::array<std::pair<double, Rgb>, 6> stops = { {
			{ 0.0, { 0.32, 0.52, 0.30 } },
			{ 300.0, { 0.45, 0.62, 0.35 } },
			{ 1000.0, { 0.75, 0.72, 0.45 } },
			{ 2000.0, { 0.62, 0.48, 0.32 } },
			{ 3500.0, { 0.50, 0.42, 0.38 } },
			{ 5000.0, { 0.95, 0.95, 0.97 } },
	} };
	return gradient(stops, h);
}

Rgb ocean_color(double h) {
	const double t = std::clamp(-h / 4000.0, 0.0, 1.0);
	return mix({ 0.30, 0.55, 0.75 }, { 0.05, 0.12, 0.30 }, std::sqrt(t));
}

Rgb hash_color(uint32_t id) {
	uint32_t x = id * 2654435761u;
	x ^= x >> 15;
	x *= 2246822519u;
	x ^= x >> 13;
	return { 0.25 + 0.7 * ((x & 255) / 255.0), 0.25 + 0.7 * (((x >> 8) & 255) / 255.0),
		0.25 + 0.7 * (((x >> 16) & 255) / 255.0) };
}

// Sombreado de relieve por celda a partir del gradiente con los vecinos.
std::vector<double> hillshade(const DrainageSimulator &sim) {
	const CubeSphere &grid = sim.grid();
	const uint32_t n = grid.cell_count();
	std::vector<double> shade(n, 1.0);
	const Vec3 light_world = Vec3(-1.0, 1.0, -0.6).normalized();
	const double exaggeration = 25.0;
	for (uint32_t c = 0; c < n; ++c) {
		if (sim.is_ocean(c)) {
			continue;
		}
		const Vec3 up = grid.center(c);
		Vec3 g;
		const auto &nb = grid.neighbors(c);
		for (uint8_t k = 0; k < nb.count; ++k) {
			const uint32_t o = nb.cell[k];
			Vec3 dir = grid.center(o) - up;
			dir = (dir - up * dir.dot(up)).normalized();
			const double h_o = sim.is_ocean(o) ? 0.0 : sim.surface(o);
			g += dir * ((h_o - sim.surface(c)) / nb.distance[k]);
		}
		g = g / std::max<double>(1.0, nb.count * 0.5);
		const Vec3 normal = (up - g * exaggeration).normalized();
		// Luz fija en el espacio tangente local: se proyecta la dirección global.
		Vec3 l = light_world - up * light_world.dot(up) * 0.5;
		l = (l.normalized() + up).normalized();
		shade[c] = std::clamp(0.35 + 0.9 * normal.dot(l), 0.3, 1.25);
	}
	return shade;
}

} // namespace

Vec3 equirect_direction(int x, int y, int width, int height) {
	const double lon = ((x + 0.5) / width) * 2.0 * PI - PI;
	const double lat = PI * 0.5 - ((y + 0.5) / height) * PI;
	const double cl = std::cos(lat);
	return { cl * std::cos(lon), std::sin(lat), cl * std::sin(lon) };
}

std::vector<uint8_t> render_map_rgb(const DrainageSimulator &sim, int width, int height, MapMode mode,
		double river_min_discharge_m3s) {
	const CubeSphere &grid = sim.grid();
	std::vector<uint8_t> out(static_cast<size_t>(width) * height * 3);

	std::vector<double> shade;
	if (mode == MapMode::RELIEF) {
		shade = hillshade(sim);
	}
	double max_discharge = 1.0;
	double max_uplift = 1e-12;
	for (uint32_t c = 0; c < grid.cell_count(); ++c) {
		max_discharge = std::max(max_discharge, sim.discharge(c));
		max_uplift = std::max(max_uplift, sim.uplift(c));
	}
	const double log_min = std::log10(std::max(1.0, river_min_discharge_m3s));
	const double log_max = std::log10(max_discharge);

	for (int y = 0; y < height; ++y) {
		for (int x = 0; x < width; ++x) {
			const uint32_t c = grid.locate(equirect_direction(x, y, width, height));
			Rgb col{ 0, 0, 0 };
			const bool ocean = sim.is_ocean(c);
			switch (mode) {
				case MapMode::RELIEF: {
					if (ocean) {
						col = ocean_color(sim.height(c));
					} else if (sim.lake_depth(c) > 1.0) {
						col = { 0.35, 0.62, 0.85 };
					} else {
						col = land_color(sim.height(c));
						col = { col.r * shade[c], col.g * shade[c], col.b * shade[c] };
						const double q = sim.discharge(c);
						if (q >= river_min_discharge_m3s) {
							const double t = log_max > log_min ? (std::log10(q) - log_min) / (log_max - log_min) : 1.0;
							col = mix(col, { 0.15, 0.40, 0.85 }, 0.55 + 0.45 * t);
						}
					}
				} break;
				case MapMode::DISCHARGE: {
					if (ocean) {
						col = { 0.02, 0.03, 0.06 };
					} else {
						const double t = std::log10(std::max(1.0, sim.discharge(c))) / std::max(1.0, log_max);
						col = mix({ 0.05, 0.05, 0.05 }, { 0.55, 0.85, 1.0 }, t * t);
					}
				} break;
				case MapMode::BASINS: {
					if (ocean) {
						col = { 0.04, 0.05, 0.10 };
					} else {
						const uint32_t b = sim.basin(c);
						col = b == DrainageSimulator::NO_CELL ? Rgb{ 1, 0, 1 } : hash_color(b);
						if (sim.discharge(c) >= river_min_discharge_m3s) {
							col = mix(col, { 0.05, 0.05, 0.15 }, 0.6);
						}
					}
				} break;
				case MapMode::UPLIFT: {
					col = ocean ? Rgb{ 0.04, 0.05, 0.10 } : mix({ 0.15, 0.15, 0.15 }, { 1.0, 0.45, 0.1 }, sim.uplift(c) / max_uplift);
				} break;
			}
			uint8_t *px = &out[(static_cast<size_t>(y) * width + x) * 3];
			px[0] = static_cast<uint8_t>(std::clamp(col.r, 0.0, 1.0) * 255.0 + 0.5);
			px[1] = static_cast<uint8_t>(std::clamp(col.g, 0.0, 1.0) * 255.0 + 0.5);
			px[2] = static_cast<uint8_t>(std::clamp(col.b, 0.0, 1.0) * 255.0 + 0.5);
		}
	}
	return out;
}

std::vector<float> render_height(const DrainageSimulator &sim, int width, int height) {
	const CubeSphere &grid = sim.grid();
	std::vector<float> out(static_cast<size_t>(width) * height);
	for (int y = 0; y < height; ++y) {
		for (int x = 0; x < width; ++x) {
			const uint32_t c = grid.locate(equirect_direction(x, y, width, height));
			out[static_cast<size_t>(y) * width + x] = static_cast<float>(sim.height(c));
		}
	}
	return out;
}

} // namespace tp
