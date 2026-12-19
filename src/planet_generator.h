#pragma once

// Clase expuesta a Godot. Envuelve el núcleo en C++ (carpeta core/) y
// convierte sus resultados a tipos de Godot (Image, PackedVector3Array...).

#include "tp/cube_sphere.h"
#include "tp/drainage.h"

#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/packed_vector3_array.hpp>

#include <memory>

namespace godot {

class PlanetGenerator : public RefCounted {
	GDCLASS(PlanetGenerator, RefCounted)

public:
	enum MapMode {
		MAP_RELIEF = 0,
		MAP_DISCHARGE = 1,
		MAP_BASINS = 2,
		MAP_UPLIFT = 3,
	};

	void set_seed(int64_t value) { seed_ = value; }
	int64_t get_seed() const { return seed_; }
	void set_resolution(int value) { resolution_ = value; }
	int get_resolution() const { return resolution_; }
	void set_iterations(int value) { iterations_ = value; }
	int get_iterations() const { return iterations_; }
	void set_ocean_fraction(double value) { ocean_fraction_ = value; }
	double get_ocean_fraction() const { return ocean_fraction_; }
	void set_radius_km(double value) { radius_km_ = value; }
	double get_radius_km() const { return radius_km_; }
	void set_river_min_discharge(double value) { river_min_discharge_ = value; }
	double get_river_min_discharge() const { return river_min_discharge_; }

	// Genera el planeta (bloqueante: llamarlo desde un hilo para no congelar la UI).
	void generate();
	bool is_generated() const { return sim_ != nullptr; }

	// Mapa equirrectangular de depuración (RGB8, ancho x ancho/2).
	Ref<Image> get_map(int width, MapMode mode) const;
	// Alturas en metros (FORMAT_RF, ancho x ancho/2).
	Ref<Image> get_height_image(int width) const;
	// Pares de puntos (esfera unitaria) de cada tramo de río con caudal suficiente.
	PackedVector3Array get_river_segments() const;
	Dictionary get_stats() const;

protected:
	static void _bind_methods();

private:
	int64_t seed_ = 1;
	int resolution_ = 128;
	int iterations_ = 150;
	double ocean_fraction_ = 0.65;
	double radius_km_ = 6371.0;
	double river_min_discharge_ = 2000.0; // m³/s

	std::unique_ptr<tp::CubeSphere> grid_;
	std::unique_ptr<tp::DrainageSimulator> sim_;
	double generation_ms_ = 0.0;
};

} // namespace godot

VARIANT_ENUM_CAST(PlanetGenerator::MapMode);
