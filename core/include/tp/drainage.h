#pragma once

// Generación del relieve macro a partir del drenaje.
//
// En lugar de generar un heightmap con ruido y después intentar trazar ríos
// sobre él (lo que produce depresiones sin salida y ríos que suben), el
// relieve surge de un modelo de evolución del paisaje:
//
//   dh/dt = U(p) - K * A^m * S^n          (ley de "stream power", n = 1)
//
// U: levantamiento tectónico, A: área de drenaje aguas arriba, S: pendiente.
// Se integra con el esquema implícito de Braun & Willett (2013), que es
// estable con pasos de tiempo grandes. Las depresiones se resuelven con
// "priority-flood + epsilon" (Barnes et al. 2014), de modo que toda celda de
// tierra tiene un camino descendente hasta el océano. Las celdas rellenadas
// se registran como lagos.
//
// Referencias:
//  - Braun & Willett (2013), "A very efficient O(n), implicit and parallel
//    method to solve the stream power equation governing fluvial incision
//    and landscape evolution". Geomorphology 180-181.
//  - Cordonnier et al. (2016), "Large Scale Terrain Generation from
//    Tectonic Uplift and Fluvial Erosion". Computer Graphics Forum 35(2).
//  - Barnes, Lehman & Mulla (2014), "Priority-flood: An optimal
//    depression-filling and watershed-labeling algorithm". Computers &
//    Geosciences 62.

#include "tp/cube_sphere.h"

#include <cstdint>
#include <functional>
#include <limits>
#include <vector>

namespace tp {

struct DrainageParams {
	uint64_t seed = 1;

	// Continentes
	double ocean_fraction = 0.65; // fracción de la superficie cubierta por océano
	double continent_frequency = 1.4; // frecuencia del ruido sobre la esfera unitaria
	double min_sea_fraction_cells = 0.002; // mares interiores más chicos se vuelven tierra
	double ocean_depth_m = 4000.0;
	double shelf_depth_m = 150.0;

	// Tectónica y erosión (unidades: metros y años)
	double max_uplift_m_per_yr = 5.0e-4;
	double mountain_frequency = 3.0;
	double coast_ramp_cells = 6.0; // distancia a la costa donde el levantamiento llega al máximo
	double erodibility = 6.0e-7; // K
	double area_exponent = 0.5; // m
	double time_step_yr = 2.5e5;
	int iterations = 150;
	double max_slope = 0.08; // pendiente máxima entre centros de celda (talud a escala macro)
	double fill_epsilon_m = 1.0e-3;
};

class DrainageSimulator {
public:
	static constexpr uint32_t NO_CELL = std::numeric_limits<uint32_t>::max();
	static constexpr double SECONDS_PER_YEAR = 365.25 * 24.0 * 3600.0;

	// progress(iteración, total) se llama durante generate(); puede ser vacío.
	using Progress = std::function<void(int, int)>;

	DrainageSimulator(const CubeSphere &grid, const DrainageParams &params);

	// Genera continentes y ejecuta la simulación completa.
	void generate(const Progress &progress = {});

	// Recalcula receptores, área de drenaje, caudal, lagos y cuencas sin
	// erosionar. Se usa cuando cambia la escorrentía (clima) o la altura.
	void recompute_flow();

	// Escorrentía anual por celda (m/año): el agua que llega a los ríos, es
	// decir la precipitación menos la evapotranspiración. Puede ser negativa
	// en lagos de zonas áridas (evaporan más de lo que reciben); el caudal
	// nunca baja de cero. Por defecto 1 m/año uniforme, que es lo que usa la
	// erosión. El clima la reemplaza y llama a recompute_flow().
	void set_runoff(std::vector<double> runoff_m_per_yr);

	// Suma delta_m a la altura de una celda de tierra (por ejemplo, por una
	// edición del terreno). No recalcula nada: después llamar a
	// recompute_flow_local() o recompute_flow().
	void adjust_height(uint32_t c, double delta_m);

	struct FlowChange {
		std::vector<uint32_t> region; // celdas recalculadas con priority-flood
		std::vector<uint32_t> receiver_changed; // celdas cuyo receptor cambió
		std::vector<uint32_t> discharge_changed; // celdas cuyo caudal cambió más que la tolerancia
	};

	// Recalcula el drenaje solo en las cuencas de las celdas dadas y en las
	// cuencas vecinas: el priority-flood (lo caro) se restringe a esa región y
	// usa como bordes el océano y la tierra de alrededor con su nivel actual.
	// Después se reconstruye el orden y se acumula el caudal en todo el
	// planeta, que es O(n) y barato.
	FlowChange recompute_flow_local(const std::vector<uint32_t> &cells, double discharge_tolerance = 0.02);

	const CubeSphere &grid() const { return grid_; }
	const DrainageParams &params() const { return params_; }

	bool is_ocean(uint32_t c) const { return ocean_[c] != 0; }
	double height(uint32_t c) const { return height_[c]; } // m, nivel del mar = 0
	double surface(uint32_t c) const { return filled_[c]; } // altura con lagos rellenados
	double lake_depth(uint32_t c) const { return ocean_[c] ? 0.0 : filled_[c] - height_[c]; }
	uint32_t receiver(uint32_t c) const { return receiver_[c]; } // NO_CELL en océano
	double drainage_area(uint32_t c) const { return drainage_area_[c]; } // m²
	double discharge(uint32_t c) const { return discharge_[c]; } // m³/s
	uint32_t basin(uint32_t c) const { return basin_[c]; } // celda de desembocadura
	double uplift(uint32_t c) const { return uplift_[c]; } // m/año

	const std::vector<double> &heights() const { return height_; }
	// Orden topológico de la tierra: cada celda aparece después de su receptor.
	const std::vector<uint32_t> &upstream_order() const { return order_; }

	double max_height() const;

private:
	void init_continents();
	void compute_receivers_and_order();
	void accumulate();
	void erode_step();
	void compute_receiver(uint32_t c);
	void rebuild_order();

	const CubeSphere &grid_;
	DrainageParams params_;

	std::vector<uint8_t> ocean_;
	std::vector<double> height_;
	std::vector<double> filled_;
	std::vector<double> uplift_;
	std::vector<double> runoff_;
	std::vector<uint32_t> receiver_;
	std::vector<double> receiver_distance_;
	std::vector<uint32_t> order_;
	std::vector<double> drainage_area_;
	std::vector<double> discharge_;
	std::vector<uint32_t> basin_;
};

} // namespace tp
