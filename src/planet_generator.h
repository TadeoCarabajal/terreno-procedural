#pragma once

// Clase expuesta a Godot. Envuelve el núcleo en C++ (carpeta core/) y
// convierte sus resultados a tipos de Godot (Image, PackedVector3Array...).

#include "tp/climate.h"
#include "tp/cube_sphere.h"
#include "tp/drainage.h"

#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/packed_color_array.hpp>
#include <godot_cpp/variant/packed_string_array.hpp>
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
		MAP_TEMPERATURE = 4,
		MAP_PRECIPITATION = 5,
		MAP_BIOMES = 6,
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
	void set_equator_temperature(double value) { equator_temperature_c_ = value; }
	double get_equator_temperature() const { return equator_temperature_c_; }
	void set_pole_temperature(double value) { pole_temperature_c_ = value; }
	double get_pole_temperature() const { return pole_temperature_c_; }
	void set_mean_precipitation(double value) { mean_precipitation_mm_ = value; }
	double get_mean_precipitation() const { return mean_precipitation_mm_; }

	// Genera el planeta: relieve, clima y caudales (bloqueante: llamarlo desde
	// un hilo para no congelar la UI).
	void generate();
	// Recalcula solo el clima y los caudales con los parámetros actuales de
	// clima, sin volver a erosionar el relieve.
	void regenerate_climate();
	bool is_generated() const { return sim_ != nullptr; }

	// Mapa equirrectangular de depuración (RGB8, ancho x ancho/2).
	Ref<Image> get_map(int width, MapMode mode) const;
	// Alturas en metros (FORMAT_RF, ancho x ancho/2).
	Ref<Image> get_height_image(int width) const;
	// Pares de puntos (esfera unitaria) de cada tramo de río con caudal suficiente.
	PackedVector3Array get_river_segments() const;
	// Temperatura media anual en °C (FORMAT_RF, ancho x ancho/2).
	Ref<Image> get_temperature_image(int width) const;
	// Precipitación anual en mm (FORMAT_RF, ancho x ancho/2).
	Ref<Image> get_precipitation_image(int width) const;
	// Índice de bioma por píxel (FORMAT_R8, ancho x ancho/2); ver get_biome_names().
	Ref<Image> get_biome_image(int width) const;
	PackedStringArray get_biome_names() const;
	PackedColorArray get_biome_colors() const;
	// Clima en una dirección desde el centro del planeta: temperature (°C),
	// precipitation (mm), runoff (mm), biome (índice), biome_name, wind (Vector3
	// tangente, módulo 0-1), height (m), discharge (m³/s).
	Dictionary get_climate_at(const Vector3 &direction) const;
	Dictionary get_stats() const;

	// Acceso desde C++ (PlanetTerrain). Son punteros compartidos: si el
	// generador vuelve a generar, quien los tenga conserva el planeta viejo.
	std::shared_ptr<tp::CubeSphere> grid_ptr() const { return grid_; }
	std::shared_ptr<tp::DrainageSimulator> drainage_ptr() const { return sim_; }
	std::shared_ptr<tp::ClimateSimulator> climate_ptr() const { return climate_; }

protected:
	static void _bind_methods();

private:
	int64_t seed_ = 1;
	int resolution_ = 128;
	int iterations_ = 150;
	double ocean_fraction_ = 0.65;
	double radius_km_ = 6371.0;
	double river_min_discharge_ = 1000.0; // m³/s
	double equator_temperature_c_ = 27.0;
	double pole_temperature_c_ = -25.0;
	double mean_precipitation_mm_ = 1000.0;

	Ref<Image> field_image(const std::vector<double> &values, int width, double scale) const;

	std::shared_ptr<tp::CubeSphere> grid_;
	std::shared_ptr<tp::DrainageSimulator> sim_;
	std::shared_ptr<tp::ClimateSimulator> climate_;
	double generation_ms_ = 0.0;
	double climate_ms_ = 0.0;
};

} // namespace godot

VARIANT_ENUM_CAST(PlanetGenerator::MapMode);
