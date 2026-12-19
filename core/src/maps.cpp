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

Rgb temperature_color(double t) {
	static const std::array<std::pair<double, Rgb>, 6> stops = { {
			{ -35.0, { 0.85, 0.90, 1.00 } },
			{ -15.0, { 0.35, 0.45, 0.85 } },
			{ 0.0, { 0.30, 0.75, 0.85 } },
			{ 10.0, { 0.45, 0.80, 0.40 } },
			{ 20.0, { 0.95, 0.80, 0.30 } },
			{ 32.0, { 0.75, 0.15, 0.10 } },
	} };
	return gradient(stops, t);
}

Rgb precipitation_color(double p_m) {
	static const std::array<std::pair<double, Rgb>, 6> stops = { {
			{ 0.0, { 0.55, 0.35, 0.20 } },
			{ 0.25, { 0.85, 0.70, 0.40 } },
			{ 0.6, { 0.75, 0.85, 0.45 } },
			{ 1.2, { 0.30, 0.70, 0.35 } },
			{ 2.0, { 0.15, 0.55, 0.65 } },
			{ 3.5, { 0.15, 0.20, 0.60 } },
	} };
	return gradient(stops, p_m);
}

void put_pixel(std::vector<uint8_t> &img, int width, int height, int x, int y, const Rgb &c, double alpha) {
	x = ((x % width) + width) % width; // el mapa se repite en longitud
	if (y < 0 || y >= height) {
		return;
	}
	uint8_t *px = &img[(static_cast<size_t>(y) * width + x) * 3];
	const double v[3] = { c.r, c.g, c.b };
	for (int i = 0; i < 3; ++i) {
		const double base = px[i] / 255.0;
		px[i] = static_cast<uint8_t>(std::clamp(base + (v[i] - base) * alpha, 0.0, 1.0) * 255.0 + 0.5);
	}
}

void draw_line(std::vector<uint8_t> &img, int width, int height, double x0, double y0, double x1, double y1,
		const Rgb &c) {
	const int steps = std::max(1, static_cast<int>(std::ceil(std::max(std::abs(x1 - x0), std::abs(y1 - y0)))));
	for (int i = 0; i <= steps; ++i) {
		const double t = static_cast<double>(i) / steps;
		put_pixel(img, width, height, static_cast<int>(std::lround(x0 + (x1 - x0) * t)),
				static_cast<int>(std::lround(y0 + (y1 - y0) * t)), c, 0.85);
	}
}

// Flechas de viento sobre una grilla regular del mapa.
void draw_wind_arrows(std::vector<uint8_t> &img, int width, int height, const CubeSphere &grid,
		const ClimateSimulator &climate) {
	const int spacing = std::max(12, width / 48);
	const Vec3 axis(0.0, 1.0, 0.0);
	const Rgb ink{ 0.08, 0.08, 0.10 };
	for (int y = spacing / 2; y < height; y += spacing) {
		for (int x = spacing / 2; x < width; x += spacing) {
			const Vec3 p = equirect_direction(x, y, width, height);
			Vec3 east = p.cross(axis);
			if (east.length() < 1e-6) {
				continue;
			}
			east = east.normalized();
			const Vec3 north = east.cross(p).normalized();
			const Vec3 &w = climate.wind(grid.locate(p));
			const double u = w.dot(east), v = w.dot(north);
			const double len = std::sqrt(u * u + v * v);
			if (len < 1e-6) {
				continue;
			}
			const double half = 0.42 * spacing * (0.4 + 0.6 * len);
			const double dx = u / len, dy = -v / len; // y del mapa crece hacia abajo
			const double x0 = x - dx * half, y0 = y - dy * half;
			const double x1 = x + dx * half, y1 = y + dy * half;
			draw_line(img, width, height, x0, y0, x1, y1, ink);
			const double head = 0.3 * spacing;
			draw_line(img, width, height, x1, y1, x1 - head * (dx * 0.8 - dy * 0.5), y1 - head * (dy * 0.8 + dx * 0.5), ink);
			draw_line(img, width, height, x1, y1, x1 - head * (dx * 0.8 + dy * 0.5), y1 - head * (dy * 0.8 - dx * 0.5), ink);
		}
	}
}

} // namespace

void biome_color(Biome b, double &r, double &g, double &bl) {
	static const std::array<Rgb, static_cast<size_t>(Biome::COUNT)> colors = { {
			{ 0.10, 0.22, 0.45 }, // océano
			{ 0.82, 0.90, 0.96 }, // banquisa
			{ 0.35, 0.62, 0.85 }, // lago
			{ 0.96, 0.97, 1.00 }, // hielo permanente
			{ 0.62, 0.66, 0.58 }, // tundra
			{ 0.20, 0.40, 0.33 }, // taiga
			{ 0.72, 0.68, 0.55 }, // desierto frío
			{ 0.70, 0.75, 0.40 }, // estepa y pradera
			{ 0.62, 0.60, 0.33 }, // matorral
			{ 0.25, 0.55, 0.22 }, // bosque templado
			{ 0.10, 0.45, 0.35 }, // selva templada
			{ 0.92, 0.80, 0.52 }, // desierto cálido
			{ 0.78, 0.72, 0.30 }, // sabana
			{ 0.45, 0.62, 0.18 }, // bosque tropical estacional
			{ 0.05, 0.40, 0.10 }, // selva tropical
	} };
	const size_t i = std::min(static_cast<size_t>(b), colors.size() - 1);
	r = colors[i].r;
	g = colors[i].g;
	bl = colors[i].b;
}

Vec3 equirect_direction(int x, int y, int width, int height) {
	const double lon = ((x + 0.5) / width) * 2.0 * PI - PI;
	const double lat = PI * 0.5 - ((y + 0.5) / height) * PI;
	const double cl = std::cos(lat);
	return { cl * std::cos(lon), std::sin(lat), cl * std::sin(lon) };
}

std::vector<uint8_t> render_map_rgb(const DrainageSimulator &sim, const ClimateSimulator *climate, int width,
		int height, MapMode mode, double river_min_discharge_m3s) {
	const CubeSphere &grid = sim.grid();
	std::vector<uint8_t> out(static_cast<size_t>(width) * height * 3);

	std::vector<double> shade;
	if (mode == MapMode::RELIEF || mode == MapMode::BIOMES) {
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
				case MapMode::TEMPERATURE: {
					if (climate) {
						col = temperature_color(climate->temperature(c));
						if (ocean) {
							col = mix(col, { 0.05, 0.08, 0.15 }, 0.45);
						}
					}
				} break;
				case MapMode::PRECIPITATION: {
					if (climate) {
						col = precipitation_color(climate->precipitation(c));
						if (ocean) {
							col = mix(col, { 0.05, 0.08, 0.15 }, 0.55);
						}
					}
				} break;
				case MapMode::BIOMES: {
					if (climate) {
						const Biome b = climate->biome(c);
						biome_color(b, col.r, col.g, col.b);
						if (ocean) {
							col = mix(col, ocean_color(sim.height(c)), b == Biome::SEA_ICE ? 0.15 : 0.6);
						} else if (b != Biome::LAKE) {
							col = { col.r * shade[c], col.g * shade[c], col.b * shade[c] };
							if (sim.discharge(c) >= river_min_discharge_m3s) {
								col = mix(col, { 0.15, 0.40, 0.85 }, 0.75);
							}
						}
					}
				} break;
			}
			uint8_t *px = &out[(static_cast<size_t>(y) * width + x) * 3];
			px[0] = static_cast<uint8_t>(std::clamp(col.r, 0.0, 1.0) * 255.0 + 0.5);
			px[1] = static_cast<uint8_t>(std::clamp(col.g, 0.0, 1.0) * 255.0 + 0.5);
			px[2] = static_cast<uint8_t>(std::clamp(col.b, 0.0, 1.0) * 255.0 + 0.5);
		}
	}
	if (mode == MapMode::PRECIPITATION && climate) {
		draw_wind_arrows(out, width, height, grid, *climate);
	}
	return out;
}

std::vector<float> render_field(const CubeSphere &grid, const std::vector<double> &values, int width, int height) {
	std::vector<float> out(static_cast<size_t>(width) * height, 0.0f);
	if (values.size() != grid.cell_count()) {
		return out;
	}
	for (int y = 0; y < height; ++y) {
		for (int x = 0; x < width; ++x) {
			out[static_cast<size_t>(y) * width + x] =
					static_cast<float>(values[grid.locate(equirect_direction(x, y, width, height))]);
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
