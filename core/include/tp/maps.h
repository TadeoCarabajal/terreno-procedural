#pragma once

// Rasterización de los datos de la grilla esférica a mapas equirrectangulares,
// para depurar y validar la simulación (en Godot y en la herramienta de consola).

#include "tp/climate.h"
#include "tp/drainage.h"

#include <cstdint>
#include <vector>

namespace tp {

enum class MapMode : int {
	RELIEF = 0, // altura con colores hipsométricos, lagos y ríos
	DISCHARGE = 1, // caudal en escala logarítmica
	BASINS = 2, // un color por cuenca de drenaje
	UPLIFT = 3, // levantamiento tectónico
	TEMPERATURE = 4, // temperatura media anual (requiere clima)
	PRECIPITATION = 5, // precipitación anual con flechas de viento (requiere clima)
	BIOMES = 6, // biomas de Whittaker con relieve y ríos (requiere clima)
};

// Color RGB [0, 1] de cada bioma, el mismo en los mapas y en la leyenda.
void biome_color(Biome b, double &r, double &g, double &bl);

// Dirección en la esfera unitaria (Y hacia arriba, como en Godot) para el
// centro del píxel (x, y) de un mapa equirrectangular de width x height.
Vec3 equirect_direction(int x, int y, int width, int height);

// Imagen RGB8 (width * height * 3 bytes). climate puede ser nulo; en ese caso
// los mapas de clima salen en negro.
std::vector<uint8_t> render_map_rgb(const DrainageSimulator &sim, const ClimateSimulator *climate, int width,
		int height, MapMode mode, double river_min_discharge_m3s);

// Cualquier valor por celda (uno por celda de la grilla) rasterizado a float.
std::vector<float> render_field(const CubeSphere &grid, const std::vector<double> &values, int width, int height);

// Altura del terreno en metros por píxel (nivel del mar = 0). En los lagos es el
// fondo, no la superficie del agua.
std::vector<float> render_height(const DrainageSimulator &sim, int width, int height);

} // namespace tp
