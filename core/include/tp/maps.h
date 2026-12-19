#pragma once

// Rasterización de los datos de la grilla esférica a mapas equirrectangulares,
// para depurar y validar la simulación (en Godot y en la herramienta de consola).

#include "tp/drainage.h"

#include <cstdint>
#include <vector>

namespace tp {

enum class MapMode : int {
	RELIEF = 0, // altura con colores hipsométricos, lagos y ríos
	DISCHARGE = 1, // caudal en escala logarítmica
	BASINS = 2, // un color por cuenca de drenaje
	UPLIFT = 3, // levantamiento tectónico
};

// Dirección en la esfera unitaria (Y hacia arriba, como en Godot) para el
// centro del píxel (x, y) de un mapa equirrectangular de width x height.
Vec3 equirect_direction(int x, int y, int width, int height);

// Imagen RGB8 (width * height * 3 bytes).
std::vector<uint8_t> render_map_rgb(const DrainageSimulator &sim, int width, int height, MapMode mode,
		double river_min_discharge_m3s);

// Altura del terreno en metros por píxel (nivel del mar = 0). En los lagos es el
// fondo, no la superficie del agua.
std::vector<float> render_height(const DrainageSimulator &sim, int width, int height);

} // namespace tp
