#pragma once

// Campo de terreno detallado para el mallado en 3D (paso 3).
//
// La altura de una columna (una dirección desde el centro del planeta) se
// arma en tres capas:
//
//  1. Relieve macro: las alturas de la grilla de drenaje (~40 km por celda)
//     interpoladas con un núcleo suave de soporte compacto, de modo que la
//     superficie es continua también entre caras del cubo.
//  2. Detalle: ruido fractal desde 40 km hasta unos 2 m. La amplitud
//     depende de la altura macro (las montañas son más ásperas que las
//     llanuras) y en zonas altas las octavas grandes pasan a ruido "ridged"
//     para formar crestas. Las octavas más chicas que dos vóxeles del nivel
//     de detalle no se evalúan (no se verían y cuestan).
//  3. Ríos: cada tramo de la red de drenaje (celda -> receptor) es una curva
//     Catmull-Rom entre centros de celda, con un desvío amplio y meandros de
//     longitud de onda ~11 veces el ancho del cauce. Alrededor de la curva el
//     relieve se aplana hasta el nivel de la ribera (llanura de inundación) y
//     dentro del cauce se excava un perfil parabólico. Ancho y profundidad
//     salen del caudal (geometría hidráulica: w ~ Q^0.5, d ~ Q^0.4). Un cauce
//     solo se dibuja en los niveles de detalle en los que mide al menos un
//     vóxel: los arroyos finos aparecen solo cerca del jugador.
//
// TerrainSource es inmutable: los hilos de mallado lo leen sin bloqueos. Si
// cambia la red de ríos se arma otro con with_rivers() y se reemplaza.

#include "tp/climate.h"
#include "tp/cube_sphere.h"
#include "tp/drainage.h"
#include "tp/noise.h"
#include "tp/vec3.h"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace tp {

struct TerrainParams {
	uint64_t seed = 1;
	double detail_scale = 1.0; // multiplica la amplitud del ruido de detalle
	double river_min_discharge = 10.0; // m³/s: por debajo no hay cauce
	double river_width_coeff = 4.0; // ancho (m) = coef * Q^0.5
	double river_depth_coeff = 0.35; // profundidad (m) = coef * Q^0.4
	double meander_amount = 1.0; // 0: cauces sin meandros
};

// Edición del terreno: unión o resta suave de una esfera.
struct TerrainEdit {
	Vec3 center; // m, coordenadas del planeta (origen en su centro)
	double radius = 1.0; // m
	bool add = false; // true agrega material, false excava
};
using EditList = std::vector<TerrainEdit>;

struct ColumnSample {
	double height = 0.0; // m sobre el nivel del mar
	float r = 0.0f, g = 0.0f, b = 0.0f; // color del bioma
	float wet = 0.0f; // 1 en el centro de un cauce, 0 fuera
};

// Tramo de río listo para medir distancias. Las posiciones están en metros
// sobre la esfera de nivel del mar.
struct RiverSegment {
	static constexpr int POINTS = 21;
	uint32_t cell = 0;
	std::array<Vec3, POINTS> p{};
	std::array<double, POINTS> arc{}; // longitud acumulada
	double length = 0.0;
	Vec3 up; // normal media del tramo
	// Por subtramo, precalculado: vector, 1/largo² y lado (unitario).
	std::array<Vec3, POINTS - 1> ab{}, side{};
	std::array<double, POINTS - 1> inv_len2{};
	double axis_radius = 0.0; // radio del eje alrededor de bound_center
	Vec3 bound_center;
	double bound_radius = 0.0;
	double discharge = 0.0; // m³/s
	double discharge_down = 0.0; // caudal del tramo siguiente (m³/s)
	double width = 0.0, depth = 0.0; // m
	double bank0 = 0.0, bank1 = 0.0; // nivel de la ribera al inicio y al final (m)
	double wander_amp = 0.0, wander_wavelength = 1.0;
	double meander_amp = 0.0, meander_wavelength = 1.0;
	double phase0 = 0.0, phase1 = 0.0, phase2 = 0.0;
	double valley_inner = 0.0, valley_outer = 0.0; // m desde el eje
	bool channel = false; // el cauce se excava a este nivel de detalle
	bool source = false; // tramo de cabecera (sin afluentes): el valle nace de a poco
	// Perfiles a lo largo del eje (PROFILE muestras parejas en longitud de
	// arco): relieve suave y ruidos de variación. Varían en escalas de km, así
	// que se precalculan por tramo en vez de evaluarlos en cada columna.
	static constexpr int PROFILE = 81;
	std::array<float, PROFILE> prof_smooth{}, prof_valley{}, prof_side{}, prof_wall{};
	bool has_profile = false;
};

class TerrainSource {
public:
	struct RiverCell {
		uint32_t receiver = DrainageSimulator::NO_CELL;
		uint32_t main_donor = DrainageSimulator::NO_CELL;
		float discharge = 0.0f; // m³/s
		float bank = 0.0f; // nivel del agua en el centro de la celda (m)
	};

	// climate puede ser nulo (colores neutros).
	TerrainSource(std::shared_ptr<const CubeSphere> grid, const DrainageSimulator &drainage,
			const ClimateSimulator *climate, const TerrainParams &params);

	// Copia con la red de ríos recalculada (mismo relieve macro y colores).
	std::shared_ptr<TerrainSource> with_rivers(const DrainageSimulator &drainage) const;

	const CubeSphere &grid() const { return *grid_; }
	double radius() const { return radius_; }
	const TerrainParams &params() const { return params_; }
	const std::vector<RiverCell> &river_cells() const { return rivers_; }

	// Altura macro suavizada (m) y color de bioma en una dirección.
	// foothill: amplitud de las colinas de piedemonte en ese punto (m).
	double macro_height(const Vec3 &dir, float *rgb = nullptr, double *foothill = nullptr) const;
	// Altura máxima que suman las colinas de piedemonte (m).
	static constexpr double MAX_FOOTHILL_AMP = 450.0;
	static constexpr double MAX_FOOTHILL = 1.3 * MAX_FOOTHILL_AMP;
	// Amplitud del ruido de detalle para una altura macro (m).
	double detail_amplitude(double macro_h) const;

	// Ríos que pueden influir en un casquete (centro y radio en metros) al
	// nivel de detalle dado (tamaño de vóxel en metros). Ordenados de menor a
	// mayor caudal, para que los ríos grandes manden en las confluencias.
	void gather_rivers(const Vec3 &center_dir, double radius_m, double voxel_m, std::vector<RiverSegment> &out) const;

	// Columna completa: macro + detalle + ríos. rivers: de gather_rivers().
	ColumnSample column(const Vec3 &dir, double voxel_m, const std::vector<RiverSegment> &rivers) const;

	// ¿Una esfera (m, coordenadas del planeta) toca el cauce de algún río?
	bool touches_river(const Vec3 &center, double radius) const;

	// Dirección de partida: tierra baja junto a un río mediano.
	Vec3 find_spawn_direction() const;

	// Mayor distancia (m) a la que un tramo de río modifica el relieve.
	double max_river_reach() const { return max_reach_; }
	// Cota inferior de la altura del terreno sin ediciones (m).
	double min_height() const { return min_base_ - 2.5 * detail_amplitude(-1.0) - 100.0; }

private:
	void build_rivers(const DrainageSimulator &drainage);
	bool make_segment(uint32_t c, double voxel_m, RiverSegment &seg) const;
	void make_profile(RiverSegment &seg) const;
	// fine: si no es nulo, recibe solo la parte de escalas chicas (< 2,4 km),
	// que también está incluida en el valor devuelto.
	double detail(const Vec3 &dir, double macro_h, double voxel_m, double *fine = nullptr) const;
	// Colinas de piedemonte: lomas redondeadas, siempre hacia arriba.
	double foothills(const Vec3 &P, double amplitude, double voxel_m) const;
	// Relieve sin las octavas chicas (escalas de 2,5 km o más).
	double smooth_height(const Vec3 &dir) const;
	double river_width(double q) const;
	double river_depth(double q) const;

	std::shared_ptr<const CubeSphere> grid_;
	TerrainParams params_;
	double radius_ = 0.0;
	double spacing_m_ = 0.0; // distancia media entre centros de celda
	double kernel_inv2_ = 0.0; // 1 / (radio del núcleo)² en la esfera unitaria

	std::vector<float> base_height_;
	std::vector<float> color_; // rgb por celda
	std::vector<float> foothill_; // amplitud de piedemonte por celda (m)
	std::vector<uint8_t> biome_;
	std::vector<uint8_t> ocean_;
	std::vector<RiverCell> rivers_;
	double max_reach_ = 0.0;
	double min_base_ = 0.0;
	double max_valley_ = 0.0;

	GradientNoise3D noise_;
	static constexpr int OCTAVES = 16;
	std::array<std::array<double, 9>, OCTAVES> rotation_{};
	std::array<Vec3, OCTAVES> offset_{};
};

// Densidad del terreno (m): negativa dentro del suelo, positiva en el aire.
// Aplica a una densidad las ediciones indicadas por which (índices en edits).
double apply_edits(double density, const Vec3 &p, const EditList &edits, const std::vector<uint32_t> &which);

struct RayHit {
	bool hit = false;
	Vec3 position; // m, coordenadas del planeta
	Vec3 normal;
	double distance = 0.0;
};

// Rayo contra el terreno con el máximo detalle (ediciones incluidas).
RayHit raycast_terrain(const TerrainSource &source, const EditList &edits, const Vec3 &origin, const Vec3 &direction,
		double max_distance, double voxel_m);

} // namespace tp
