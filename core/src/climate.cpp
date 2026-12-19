#include "tp/climate.h"

#include "tp/noise.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <queue>
#include <utility>

namespace tp {

namespace {

constexpr double PI = 3.14159265358979323846;
constexpr double DEG = PI / 180.0;

// Vapor de saturación relativo al de 0 °C (fórmula de Magnus). Sirve como
// "capacidad" del aire: se multiplica por ~7% por cada grado.
double saturation(double t_c) {
	t_c = std::max(t_c, -60.0);
	return std::exp(17.27 * t_c / (t_c + 237.3));
}

// Eficiencia de la lluvia de gran escala según la latitud (grados): máxima en
// la zona de convergencia intertropical, mínima bajo la subsidencia
// subtropical (~30°) y de nuevo alta en el frente polar (~55-60°).
double latitude_rain_efficiency(double abs_lat_deg) {
	const double itcz = std::exp(-std::pow(abs_lat_deg / 10.0, 2.0));
	const double front = std::exp(-std::pow((abs_lat_deg - 55.0) / 12.0, 2.0));
	return 0.2 + 1.0 * itcz + 0.6 * front;
}

} // namespace

const char *biome_name(Biome b) {
	switch (b) {
		case Biome::OCEAN:
			return "Océano";
		case Biome::SEA_ICE:
			return "Banquisa";
		case Biome::LAKE:
			return "Lago";
		case Biome::ICE_SHEET:
			return "Hielo permanente";
		case Biome::TUNDRA:
			return "Tundra";
		case Biome::BOREAL_FOREST:
			return "Taiga";
		case Biome::COLD_DESERT:
			return "Desierto frío";
		case Biome::TEMPERATE_GRASSLAND:
			return "Estepa y pradera";
		case Biome::SHRUBLAND:
			return "Matorral";
		case Biome::TEMPERATE_FOREST:
			return "Bosque templado";
		case Biome::TEMPERATE_RAINFOREST:
			return "Selva templada";
		case Biome::HOT_DESERT:
			return "Desierto cálido";
		case Biome::SAVANNA:
			return "Sabana";
		case Biome::TROPICAL_SEASONAL_FOREST:
			return "Bosque tropical estacional";
		case Biome::TROPICAL_RAINFOREST:
			return "Selva tropical";
		case Biome::COUNT:
			break;
	}
	return "?";
}

ClimateSimulator::ClimateSimulator(const DrainageSimulator &terrain, const ClimateParams &params) :
		terrain_(terrain), grid_(terrain.grid()), params_(params) {
	const uint32_t n = grid_.cell_count();
	continentality_.assign(n, 0.0);
	temperature_.assign(n, 0.0);
	wind_.assign(n, Vec3());
	precipitation_.assign(n, 0.0);
	evapotranspiration_.assign(n, 0.0);
	runoff_.assign(n, 0.0);
	biome_.assign(n, static_cast<uint8_t>(Biome::OCEAN));
}

void ClimateSimulator::generate() {
	compute_continentality();
	compute_temperature();
	compute_wind();
	compute_precipitation();
	compute_water_balance();
	compute_biomes();
}

void ClimateSimulator::apply_to_drainage(DrainageSimulator &terrain) const {
	terrain.set_runoff(runoff_);
	terrain.recompute_flow();
}

double ClimateSimulator::base_temperature(double latitude_rad, double altitude_m) const {
	const double sea_level = params_.pole_temperature_c +
			(params_.equator_temperature_c - params_.pole_temperature_c) * std::cos(latitude_rad);
	return sea_level - params_.lapse_rate_c_per_km * std::max(0.0, altitude_m) / 1000.0;
}

double ClimateSimulator::potential_evapotranspiration(double temperature_c) {
	// Ajuste simple a valores terrestres: ~0,4 m/año a 0 °C, ~1,9 m/año a 27 °C.
	return 0.40 * std::exp(0.058 * std::clamp(temperature_c, -40.0, 45.0));
}

Biome ClimateSimulator::classify(double t, double p_m) {
	if (t < -10.0) {
		return Biome::ICE_SHEET;
	}
	if (t < -4.0) {
		return Biome::TUNDRA;
	}
	if (t < 3.0) {
		if (p_m < 0.25) {
			return t >= 0.0 ? Biome::COLD_DESERT : Biome::TUNDRA;
		}
		return Biome::BOREAL_FOREST;
	}
	if (t < 20.0) {
		if (p_m < 0.20 + 0.012 * t) {
			return Biome::COLD_DESERT;
		}
		if (p_m < 0.50 + 0.020 * t) {
			return Biome::TEMPERATE_GRASSLAND;
		}
		if (t >= 10.0 && p_m < 0.80 + 0.030 * t) {
			return Biome::SHRUBLAND;
		}
		if (p_m < 2.2) {
			return Biome::TEMPERATE_FOREST;
		}
		return Biome::TEMPERATE_RAINFOREST;
	}
	if (p_m < 0.25 + 0.015 * t) {
		return Biome::HOT_DESERT;
	}
	if (p_m < 1.4) {
		return Biome::SAVANNA;
	}
	if (p_m < 2.4) {
		return Biome::TROPICAL_SEASONAL_FOREST;
	}
	return Biome::TROPICAL_RAINFOREST;
}

void ClimateSimulator::compute_continentality() {
	// Distancia a la costa (Dijkstra con origen en todo el océano).
	const uint32_t n = grid_.cell_count();
	std::vector<double> dist(n, 1e300);
	using Entry = std::pair<double, uint32_t>;
	std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> heap;
	for (uint32_t c = 0; c < n; ++c) {
		if (terrain_.is_ocean(c)) {
			dist[c] = 0.0;
			heap.emplace(0.0, c);
		}
	}
	while (!heap.empty()) {
		const auto [d, c] = heap.top();
		heap.pop();
		if (d > dist[c]) {
			continue;
		}
		const auto &nb = grid_.neighbors(c);
		for (uint8_t k = 0; k < nb.count; ++k) {
			const uint32_t o = nb.cell[k];
			const double nd = d + nb.distance[k];
			if (nd < dist[o]) {
				dist[o] = nd;
				heap.emplace(nd, o);
			}
		}
	}
	const double scale = std::max(1.0, params_.continentality_distance_km * 1000.0);
	for (uint32_t c = 0; c < n; ++c) {
		continentality_[c] = dist[c] >= 1e299 ? 1.0 : 1.0 - std::exp(-dist[c] / scale);
	}
}

void ClimateSimulator::compute_temperature() {
	const uint32_t n = grid_.cell_count();
	for (uint32_t c = 0; c < n; ++c) {
		const double lat = std::asin(std::clamp(grid_.center(c).y, -1.0, 1.0));
		const double altitude = terrain_.is_ocean(c) ? 0.0 : terrain_.surface(c);
		const double s2 = std::sin(lat) * std::sin(lat);
		const double continental = params_.continental_warming_c -
				(params_.continental_warming_c + params_.continental_cooling_c) * s2;
		temperature_[c] = base_temperature(lat, altitude) + continentality_[c] * continental;
	}
}

void ClimateSimulator::compute_wind() {
	const uint32_t n = grid_.cell_count();
	const GradientNoise3D noise(params_.seed * 0xD1B54A32D192ED03ULL + 11);
	const Vec3 axis(0.0, 1.0, 0.0);
	const double max_turn = params_.wind_noise_degrees * DEG;
	for (uint32_t c = 0; c < n; ++c) {
		const Vec3 &p = grid_.center(c);
		const double lat = std::asin(std::clamp(p.y, -1.0, 1.0));
		Vec3 east = p.cross(axis);
		if (east.length() < 1e-9) {
			east = Vec3(1.0, 0.0, 0.0).cross(p);
		}
		east = east.normalized();
		const Vec3 north = east.cross(p).normalized();
		// Hacia el este = longitud creciente (a la derecha en el mapa).

		// sin(6|φ|) cambia de signo en 30° y 60°: tres bandas por hemisferio.
		const double s6 = std::sin(6.0 * std::abs(lat));
		const double band = s6 >= 0.0 ? 1.0 : -1.0;
		const double magnitude = 0.35 + 0.65 * std::abs(s6);
		// Alisios y polares: del este y hacia el ecuador. Oestes: del oeste y hacia el polo.
		const double u = -band * magnitude;
		const double v_poleward = -0.4 * band * magnitude;
		const double v = (lat >= 0.0 ? 1.0 : -1.0) * v_poleward;

		const double turn = max_turn * noise.fbm(p * 2.0, 3);
		const double speed_mod = 1.0 + 0.2 * noise.fbm(p * 2.0 + Vec3(17.0, 3.0, -5.0), 3);
		const double cu = std::cos(turn), su = std::sin(turn);
		const double ru = u * cu - v * su;
		const double rv = u * su + v * cu;
		Vec3 w = (east * ru + north * rv) * speed_mod;
		const double len = w.length();
		if (len > 1.0) {
			w = w / len;
		}
		wind_[c] = w;
	}
}

void ClimateSimulator::compute_precipitation() {
	const uint32_t n = grid_.cell_count();
	const double total_area = 4.0 * PI * grid_.radius() * grid_.radius();
	const double cell_m = std::sqrt(total_area / n);
	const double cell_km = cell_m / 1000.0;
	const double cell_angle = cell_m / grid_.radius();

	// Relieve suavizado (~2-3 celdas): el ascenso orográfico y el
	// enfriamiento del aire responden a la forma general de las montañas, no
	// a cada valle de la grilla macro. El mar cuenta como nivel 0.
	std::vector<double> smooth(n), tmp(n);
	for (uint32_t c = 0; c < n; ++c) {
		smooth[c] = terrain_.is_ocean(c) ? 0.0 : terrain_.surface(c);
	}
	const double smooth_cells = params_.terrain_smoothing_km / cell_km;
	const int smooth_passes = std::clamp(static_cast<int>(std::lround(smooth_cells * smooth_cells)), 0, 64);
	for (int it = 0; it < smooth_passes; ++it) {
		for (uint32_t c = 0; c < n; ++c) {
			const auto &nb = grid_.neighbors(c);
			double sum = smooth[c];
			for (uint8_t k = 0; k < nb.count; ++k) {
				sum += smooth[nb.cell[k]];
			}
			tmp[c] = sum / (1.0 + nb.count);
		}
		smooth.swap(tmp);
	}

	// Datos fijos por celda. Esquema semilagrangiano: el aire que llega a
	// una celda viene de un punto a barlovento, a la distancia que recorre
	// el viento en una pasada; su vapor se interpola entre las celdas
	// cercanas a ese punto. Es robusto frente a la geometría irregular de la
	// cube-sphere (no acumula vapor en las aristas del cubo).
	constexpr int MAX_SOURCES = CubeSphere::MAX_NEIGHBORS + 1;
	struct Flow {
		std::array<uint32_t, MAX_SOURCES> source{};
		std::array<float, MAX_SOURCES> weight{};
		uint8_t count = 0;
		float rain_fraction = 0.0f; // fracción que llueve por ascenso de gran escala y orográfico
		float capacity = 0.0f; // vapor máximo (saturación)
		float ocean_target = 0.0f; // vapor al que tiende sobre el mar
	};
	std::vector<Flow> flow(n);
	const double evap_fraction = 1.0 - std::exp(-cell_km / 600.0);

	for (uint32_t c = 0; c < n; ++c) {
		const Vec3 &p = grid_.center(c);
		const Vec3 &w = wind_[c];
		const double speed = w.length();
		Flow &f = flow[c];

		// Punto de origen del aire.
		const double travel = std::clamp(speed, 0.25, 1.0) * cell_angle;
		const Vec3 q = speed > 1e-9 ? (p - (w / speed) * travel).normalized() : p;
		const uint32_t u = grid_.locate(q);
		const auto &nb = grid_.neighbors(u);
		double sum = 0.0, upwind_height = 0.0;
		const double sigma = 0.5 * cell_angle;
		for (int k = -1; k < nb.count; ++k) {
			const uint32_t s = k < 0 ? u : nb.cell[k];
			const double d = angle_between(q, grid_.center(s)) / sigma;
			const double wt = std::exp(-d * d);
			f.source[f.count] = s;
			f.weight[f.count] = static_cast<float>(wt);
			++f.count;
			sum += wt;
			upwind_height += wt * smooth[s];
		}
		for (int k = 0; k < f.count; ++k) {
			f.weight[k] = static_cast<float>(f.weight[k] / sum);
		}
		const double rise = std::max(0.0, smooth[c] - upwind_height / sum);

		const double lat_deg = std::abs(std::asin(std::clamp(p.y, -1.0, 1.0))) / DEG;
		const double large_scale = 1.0 - std::exp(-cell_km * latitude_rain_efficiency(lat_deg) / params_.rain_length_km);
		const double orographic = 1.0 - std::exp(-rise / std::max(1.0, params_.orographic_height_m));
		f.rain_fraction = static_cast<float>(1.0 - (1.0 - large_scale) * (1.0 - orographic));

		// Temperatura del aire a la altura del relieve suavizado.
		const double altitude = terrain_.is_ocean(c) ? 0.0 : terrain_.surface(c);
		const double t = temperature_[c] + params_.lapse_rate_c_per_km * (altitude - smooth[c]) / 1000.0;
		f.capacity = static_cast<float>(saturation(t));
		if (terrain_.is_ocean(c)) {
			// El agua de mar no baja de -2 °C; sobre la banquisa casi no hay evaporación.
			const double ice = t < -6.0 ? 0.1 : 1.0;
			f.ocean_target = static_cast<float>(ice * params_.ocean_relative_humidity * saturation(std::max(t, -2.0)));
		}
	}

	// Se itera hasta que el vapor recorre la distancia pedida; la lluvia se
	// promedia en el último cuarto, cuando el campo ya es estacionario.
	const int passes = std::clamp(static_cast<int>(params_.transport_distance_km / cell_km), 32, 4000);
	const int average_from = passes - std::max(1, passes / 4);
	std::vector<float> vapor(n, 0.0f), next(n, 0.0f);
	std::vector<double> rain_sum(n, 0.0);
	for (uint32_t c = 0; c < n; ++c) {
		vapor[c] = flow[c].ocean_target;
	}
	const float recycling = static_cast<float>(std::clamp(params_.land_recycling, 0.0, 0.95));
	const float evap = static_cast<float>(evap_fraction);

	for (int pass = 0; pass < passes; ++pass) {
		const bool record = pass >= average_from;
		for (uint32_t c = 0; c < n; ++c) {
			const Flow &f = flow[c];
			float w = 0.0f;
			for (int k = 0; k < f.count; ++k) {
				w += f.weight[k] * vapor[f.source[k]];
			}
			const bool ocean = terrain_.is_ocean(c);
			if (ocean && w < f.ocean_target) {
				w += evap * (f.ocean_target - w);
			}
			float rain = w * f.rain_fraction;
			w -= rain;
			if (w > f.capacity) {
				rain += w - f.capacity;
				w = f.capacity;
			}
			if (!ocean) {
				w += recycling * rain;
			}
			if (record) {
				rain_sum[c] += rain;
			}
			next[c] = w;
		}
		vapor.swap(next);
	}

	// Un suavizado leve quita el ruido de celda a celda.
	for (int it = 0; it < 2; ++it) {
		for (uint32_t c = 0; c < n; ++c) {
			const auto &nb = grid_.neighbors(c);
			double sum = 2.0 * rain_sum[c];
			for (uint8_t k = 0; k < nb.count; ++k) {
				sum += rain_sum[nb.cell[k]];
			}
			tmp[c] = sum / (2.0 + nb.count);
		}
		rain_sum.swap(tmp);
	}

	// Escala a metros por año para que la media del planeta sea la pedida.
	double weighted = 0.0;
	for (uint32_t c = 0; c < n; ++c) {
		weighted += rain_sum[c] * grid_.area(c);
	}
	const double scale = weighted > 0.0 ? params_.mean_precipitation_m_per_yr * total_area / weighted : 0.0;
	for (uint32_t c = 0; c < n; ++c) {
		precipitation_[c] = rain_sum[c] * scale;
	}
}

void ClimateSimulator::compute_water_balance() {
	const uint32_t n = grid_.cell_count();
	const double omega = std::max(1.01, params_.budyko_omega);
	for (uint32_t c = 0; c < n; ++c) {
		evapotranspiration_[c] = 0.0;
		runoff_[c] = 0.0;
		if (terrain_.is_ocean(c)) {
			continue;
		}
		const double p = precipitation_[c];
		const double pet = potential_evapotranspiration(temperature_[c]);
		if (terrain_.lake_depth(c) > 1.0) {
			// Superficie libre: evapora el potencial; en zonas áridas el lago pierde agua.
			evapotranspiration_[c] = pet;
			runoff_[c] = p - pet;
			continue;
		}
		if (p <= 0.0) {
			continue;
		}
		// Fu (1981): ET/P = 1 + φ - (1 + φ^ω)^(1/ω), con φ = PET/P (índice de aridez).
		const double phi = pet / p;
		const double ratio = 1.0 + phi - std::pow(1.0 + std::pow(phi, omega), 1.0 / omega);
		const double et = p * std::clamp(ratio, 0.0, 1.0);
		evapotranspiration_[c] = et;
		runoff_[c] = p - et;
	}
}

void ClimateSimulator::compute_biomes() {
	const uint32_t n = grid_.cell_count();
	for (uint32_t c = 0; c < n; ++c) {
		Biome b;
		if (terrain_.is_ocean(c)) {
			b = temperature_[c] < -6.0 ? Biome::SEA_ICE : Biome::OCEAN;
		} else if (terrain_.lake_depth(c) > 1.0) {
			b = temperature_[c] < -10.0 ? Biome::ICE_SHEET : Biome::LAKE;
		} else {
			b = classify(temperature_[c], precipitation_[c]);
		}
		biome_[c] = static_cast<uint8_t>(b);
	}
}

} // namespace tp
