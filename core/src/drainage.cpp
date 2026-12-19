#include "tp/drainage.h"

#include "tp/noise.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <queue>
#include <utility>

namespace tp {

namespace {

double smoothstep(double e0, double e1, double x) {
	const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
	return t * t * (3.0 - 2.0 * t);
}

// Distancia en celdas (BFS) desde el borde de la región marcada por inside[c]
// hacia adentro. Las celdas de la región que tocan el exterior valen 1.
std::vector<int> distance_from_border(const CubeSphere &grid, const std::vector<uint8_t> &inside) {
	const uint32_t n = grid.cell_count();
	std::vector<int> dist(n, -1);
	std::deque<uint32_t> queue;
	for (uint32_t c = 0; c < n; ++c) {
		if (!inside[c]) {
			continue;
		}
		const auto &nb = grid.neighbors(c);
		for (uint8_t k = 0; k < nb.count; ++k) {
			if (!inside[nb.cell[k]]) {
				dist[c] = 1;
				queue.push_back(c);
				break;
			}
		}
	}
	while (!queue.empty()) {
		const uint32_t c = queue.front();
		queue.pop_front();
		const auto &nb = grid.neighbors(c);
		for (uint8_t k = 0; k < nb.count; ++k) {
			const uint32_t o = nb.cell[k];
			if (inside[o] && dist[o] < 0) {
				dist[o] = dist[c] + 1;
				queue.push_back(o);
			}
		}
	}
	for (uint32_t c = 0; c < n; ++c) {
		if (inside[c] && dist[c] < 0) {
			dist[c] = 1 << 20; // región sin borde (no debería pasar)
		}
	}
	return dist;
}

} // namespace

DrainageSimulator::DrainageSimulator(const CubeSphere &grid, const DrainageParams &params) :
		grid_(grid), params_(params) {
	const uint32_t n = grid_.cell_count();
	ocean_.assign(n, 0);
	height_.assign(n, 0.0);
	filled_.assign(n, 0.0);
	uplift_.assign(n, 0.0);
	runoff_.assign(n, 1.0);
	receiver_.assign(n, NO_CELL);
	receiver_distance_.assign(n, 0.0);
	drainage_area_.assign(n, 0.0);
	discharge_.assign(n, 0.0);
	basin_.assign(n, NO_CELL);
}

void DrainageSimulator::set_runoff(std::vector<double> runoff_m_per_yr) {
	if (runoff_m_per_yr.size() == grid_.cell_count()) {
		runoff_ = std::move(runoff_m_per_yr);
	}
}

void DrainageSimulator::init_continents() {
	const uint32_t n = grid_.cell_count();
	const GradientNoise3D continent_noise(params_.seed);
	const GradientNoise3D detail_noise(params_.seed ^ 0xA5A5A5A5DEADBEEFULL);
	const GradientNoise3D mountain_noise(params_.seed * 0x9E3779B97F4A7C15ULL + 7);

	// 1) Campo continental y umbral por cuantil: así la fracción de océano
	//    es exactamente la pedida, sea cual sea la semilla.
	std::vector<double> field(n);
	for (uint32_t c = 0; c < n; ++c) {
		const Vec3 p = grid_.center(c);
		field[c] = continent_noise.fbm(p * params_.continent_frequency, 5, 2.0, 0.5) +
				0.25 * detail_noise.fbm(p * (params_.continent_frequency * 4.0), 4, 2.0, 0.5);
	}
	std::vector<double> sorted = field;
	const double frac = std::clamp(params_.ocean_fraction, 0.01, 0.99);
	const size_t k = static_cast<size_t>(frac * (n - 1));
	std::nth_element(sorted.begin(), sorted.begin() + k, sorted.end());
	const double threshold = sorted[k];
	for (uint32_t c = 0; c < n; ++c) {
		ocean_[c] = field[c] <= threshold ? 1 : 0;
	}

	// 2) Los mares interiores muy chicos funcionarían como sumideros
	//    artificiales: se convierten en tierra y, si quedan como depresión,
	//    el relleno los transforma en lagos con desagüe.
	{
		std::vector<uint32_t> label(n, NO_CELL);
		std::vector<uint32_t> members;
		const size_t min_cells = static_cast<size_t>(params_.min_sea_fraction_cells * n);
		for (uint32_t start = 0; start < n; ++start) {
			if (!ocean_[start] || label[start] != NO_CELL) {
				continue;
			}
			members.clear();
			members.push_back(start);
			label[start] = start;
			for (size_t q = 0; q < members.size(); ++q) {
				const auto &nb = grid_.neighbors(members[q]);
				for (uint8_t j = 0; j < nb.count; ++j) {
					const uint32_t o = nb.cell[j];
					if (ocean_[o] && label[o] == NO_CELL) {
						label[o] = start;
						members.push_back(o);
					}
				}
			}
			if (members.size() < min_cells) {
				for (uint32_t c : members) {
					ocean_[c] = 0;
				}
			}
		}
	}

	// 3) Levantamiento: nulo en la costa, crece tierra adentro y se modula
	//    con ruido "ridged" para formar cordilleras.
	std::vector<uint8_t> land(n);
	for (uint32_t c = 0; c < n; ++c) {
		land[c] = ocean_[c] ? 0 : 1;
	}
	const std::vector<int> dist_land = distance_from_border(grid_, land);
	const std::vector<int> dist_ocean = distance_from_border(grid_, ocean_);

	Pcg32 rng(params_.seed, 0xC0FFEEULL);
	for (uint32_t c = 0; c < n; ++c) {
		const Vec3 p = grid_.center(c);
		if (ocean_[c]) {
			const double t = smoothstep(0.0, 8.0, static_cast<double>(dist_ocean[c]));
			height_[c] = -(params_.shelf_depth_m + (params_.ocean_depth_m - params_.shelf_depth_m) * t);
			uplift_[c] = 0.0;
		} else {
			const double ramp = smoothstep(0.0, params_.coast_ramp_cells, static_cast<double>(dist_land[c]));
			const double ridges = mountain_noise.ridged(p * params_.mountain_frequency, 5, 2.1, 0.5);
			const double shape = 0.15 + 0.85 * ridges * ridges;
			uplift_[c] = params_.max_uplift_m_per_yr * ramp * shape;
			height_[c] = 1.0 + 9.0 * rng.next_double(); // relieve inicial casi plano
		}
	}
}

void DrainageSimulator::compute_receivers_and_order() {
	const uint32_t n = grid_.cell_count();
	const double eps = params_.fill_epsilon_m;

	// Priority-flood + epsilon desde la costa. El orden en que salen las
	// celdas del heap es no decreciente en altura rellenada, así que sirve
	// directamente como orden topológico (receptor antes que donante).
	using Entry = std::pair<double, uint32_t>;
	std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> heap;
	std::vector<uint8_t> visited(n, 0);
	order_.clear();

	for (uint32_t c = 0; c < n; ++c) {
		if (!ocean_[c]) {
			continue;
		}
		visited[c] = 1;
		filled_[c] = height_[c];
		const auto &nb = grid_.neighbors(c);
		for (uint8_t k = 0; k < nb.count; ++k) {
			if (!ocean_[nb.cell[k]]) {
				heap.emplace(0.0, c); // la costa drena al nivel del mar
				break;
			}
		}
	}

	while (!heap.empty()) {
		const auto [level, c] = heap.top();
		heap.pop();
		if (!ocean_[c]) {
			order_.push_back(c);
		}
		const auto &nb = grid_.neighbors(c);
		for (uint8_t k = 0; k < nb.count; ++k) {
			const uint32_t o = nb.cell[k];
			if (visited[o]) {
				continue;
			}
			visited[o] = 1;
			filled_[o] = std::max(height_[o], level + eps);
			heap.emplace(filled_[o], o);
		}
	}

	// Si no hubiera océano (no debería pasar), la tierra no visitada queda
	// sin receptor y no participa del drenaje.

	// Receptor = vecino de descenso más empinado sobre la superficie rellenada.
	for (uint32_t c = 0; c < n; ++c) {
		receiver_[c] = NO_CELL;
		receiver_distance_[c] = 0.0;
		if (ocean_[c] || !visited[c]) {
			continue;
		}
		const auto &nb = grid_.neighbors(c);
		double best_slope = 0.0;
		for (uint8_t k = 0; k < nb.count; ++k) {
			const uint32_t o = nb.cell[k];
			const double h_o = ocean_[o] ? 0.0 : filled_[o];
			const double slope = (filled_[c] - h_o) / nb.distance[k];
			if (slope > best_slope) {
				best_slope = slope;
				receiver_[c] = o;
				receiver_distance_[c] = nb.distance[k];
			}
		}
	}
}

void DrainageSimulator::accumulate() {
	const uint32_t n = grid_.cell_count();
	for (uint32_t c = 0; c < n; ++c) {
		drainage_area_[c] = ocean_[c] ? 0.0 : grid_.area(c);
		discharge_[c] = ocean_[c] ? 0.0 : grid_.area(c) * runoff_[c] / SECONDS_PER_YEAR;
	}
	// De aguas arriba hacia aguas abajo: recorrido inverso del orden.
	for (auto it = order_.rbegin(); it != order_.rend(); ++it) {
		const uint32_t c = *it;
		// Ya llegó todo lo de aguas arriba: un lago árido no puede dar caudal negativo.
		discharge_[c] = std::max(0.0, discharge_[c]);
		const uint32_t r = receiver_[c];
		if (r != NO_CELL && !ocean_[r]) {
			drainage_area_[r] += drainage_area_[c];
			discharge_[r] += discharge_[c];
		}
	}
	// Cuencas: cada celda hereda la desembocadura de su receptor.
	for (uint32_t c = 0; c < n; ++c) {
		basin_[c] = NO_CELL;
	}
	for (const uint32_t c : order_) {
		const uint32_t r = receiver_[c];
		if (r == NO_CELL) {
			continue;
		}
		basin_[c] = ocean_[r] ? c : basin_[r];
	}
}

void DrainageSimulator::erode_step() {
	const double k = params_.erodibility;
	const double m = params_.area_exponent;
	const double dt = params_.time_step_yr;
	const double max_slope = params_.max_slope;

	// Braun & Willett, n = 1: se resuelve de aguas abajo hacia aguas arriba,
	// usando la altura ya actualizada del receptor.
	for (const uint32_t c : order_) {
		const uint32_t r = receiver_[c];
		if (r == NO_CELL) {
			continue;
		}
		const double h_r = ocean_[r] ? 0.0 : height_[r];
		const double d = receiver_distance_[c];
		const double f = k * std::pow(drainage_area_[c], m) * dt / d;
		double h = (height_[c] + uplift_[c] * dt + f * h_r) / (1.0 + f);
		// Talud macro: evita picos irreales donde el área de drenaje es mínima.
		h = std::min(h, h_r + max_slope * d);
		height_[c] = h;
	}
}

void DrainageSimulator::generate(const Progress &progress) {
	init_continents();
	const int total = std::max(0, params_.iterations);
	for (int it = 0; it < total; ++it) {
		compute_receivers_and_order();
		accumulate();
		erode_step();
		if (progress) {
			progress(it + 1, total);
		}
	}
	recompute_flow();
}

void DrainageSimulator::recompute_flow() {
	compute_receivers_and_order();
	accumulate();
}

double DrainageSimulator::max_height() const {
	double best = 0.0;
	for (double h : height_) {
		best = std::max(best, h);
	}
	return best;
}

} // namespace tp
