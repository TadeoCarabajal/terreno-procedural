#include "planet_generator.h"

#include "tp/maps.h"

#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/packed_byte_array.hpp>
#include <godot_cpp/variant/utility_functions.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>

namespace godot {

void PlanetGenerator::generate() {
	const auto t0 = std::chrono::steady_clock::now();
	climate_.reset();
	sim_.reset();
	grid_ = std::make_unique<tp::CubeSphere>(std::clamp(resolution_, 8, 1024), radius_km_ * 1000.0);

	tp::DrainageParams params;
	params.seed = static_cast<uint64_t>(seed_);
	params.iterations = std::max(0, iterations_);
	params.ocean_fraction = ocean_fraction_;
	sim_ = std::make_unique<tp::DrainageSimulator>(*grid_, params);
	sim_->generate();
	regenerate_climate();

	generation_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void PlanetGenerator::regenerate_climate() {
	ERR_FAIL_COND_MSG(!sim_, "Llamá a generate() antes de regenerar el clima.");
	const auto t0 = std::chrono::steady_clock::now();
	tp::ClimateParams params;
	params.seed = static_cast<uint64_t>(seed_);
	params.equator_temperature_c = equator_temperature_c_;
	params.pole_temperature_c = pole_temperature_c_;
	params.mean_precipitation_m_per_yr = std::max(0.0, mean_precipitation_mm_) / 1000.0;
	climate_ = std::make_unique<tp::ClimateSimulator>(*sim_, params);
	climate_->generate();
	climate_->apply_to_drainage(*sim_);
	climate_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

Ref<Image> PlanetGenerator::field_image(const std::vector<double> &values, int width, double scale) const {
	width = std::clamp(width, 16, 8192);
	const int height = width / 2;
	auto field = tp::render_field(*grid_, values, width, height);
	if (scale != 1.0) {
		for (float &v : field) {
			v = static_cast<float>(v * scale);
		}
	}
	PackedByteArray bytes;
	bytes.resize(static_cast<int64_t>(field.size() * sizeof(float)));
	std::memcpy(bytes.ptrw(), field.data(), field.size() * sizeof(float));
	return Image::create_from_data(width, height, false, Image::FORMAT_RF, bytes);
}

Ref<Image> PlanetGenerator::get_temperature_image(int width) const {
	ERR_FAIL_COND_V_MSG(!climate_, Ref<Image>(), "Llamá a generate() antes de pedir mapas.");
	return field_image(climate_->temperatures(), width, 1.0);
}

Ref<Image> PlanetGenerator::get_precipitation_image(int width) const {
	ERR_FAIL_COND_V_MSG(!climate_, Ref<Image>(), "Llamá a generate() antes de pedir mapas.");
	return field_image(climate_->precipitations(), width, 1000.0);
}

Ref<Image> PlanetGenerator::get_biome_image(int width) const {
	ERR_FAIL_COND_V_MSG(!climate_, Ref<Image>(), "Llamá a generate() antes de pedir mapas.");
	width = std::clamp(width, 16, 8192);
	const int height = width / 2;
	PackedByteArray bytes;
	bytes.resize(static_cast<int64_t>(width) * height);
	uint8_t *dst = bytes.ptrw();
	for (int y = 0; y < height; ++y) {
		for (int x = 0; x < width; ++x) {
			const uint32_t c = grid_->locate(tp::equirect_direction(x, y, width, height));
			dst[static_cast<size_t>(y) * width + x] = static_cast<uint8_t>(climate_->biome(c));
		}
	}
	return Image::create_from_data(width, height, false, Image::FORMAT_R8, bytes);
}

PackedStringArray PlanetGenerator::get_biome_names() const {
	PackedStringArray out;
	for (int b = 0; b < static_cast<int>(tp::Biome::COUNT); ++b) {
		out.push_back(String::utf8(tp::biome_name(static_cast<tp::Biome>(b))));
	}
	return out;
}

PackedColorArray PlanetGenerator::get_biome_colors() const {
	PackedColorArray out;
	for (int b = 0; b < static_cast<int>(tp::Biome::COUNT); ++b) {
		double r, g, bl;
		tp::biome_color(static_cast<tp::Biome>(b), r, g, bl);
		out.push_back(Color(r, g, bl));
	}
	return out;
}

Dictionary PlanetGenerator::get_climate_at(const Vector3 &direction) const {
	Dictionary d;
	ERR_FAIL_COND_V_MSG(!climate_, d, "Llamá a generate() antes de consultar el clima.");
	const uint32_t c = grid_->locate(tp::Vec3(direction.x, direction.y, direction.z));
	const tp::Vec3 &w = climate_->wind(c);
	d["temperature"] = climate_->temperature(c);
	d["precipitation"] = climate_->precipitation(c) * 1000.0;
	d["runoff"] = climate_->runoff(c) * 1000.0;
	d["biome"] = static_cast<int64_t>(climate_->biome(c));
	d["biome_name"] = String::utf8(tp::biome_name(climate_->biome(c)));
	d["wind"] = Vector3(w.x, w.y, w.z);
	d["height"] = sim_->is_ocean(c) ? sim_->height(c) : sim_->surface(c);
	d["discharge"] = sim_->discharge(c);
	return d;
}

Ref<Image> PlanetGenerator::get_map(int width, MapMode mode) const {
	ERR_FAIL_COND_V_MSG(!sim_, Ref<Image>(), "Llamá a generate() antes de pedir mapas.");
	width = std::clamp(width, 16, 8192);
	const int height = width / 2;
	const auto rgb = tp::render_map_rgb(*sim_, climate_.get(), width, height, static_cast<tp::MapMode>(mode), river_min_discharge_);
	PackedByteArray bytes;
	bytes.resize(static_cast<int64_t>(rgb.size()));
	std::memcpy(bytes.ptrw(), rgb.data(), rgb.size());
	return Image::create_from_data(width, height, false, Image::FORMAT_RGB8, bytes);
}

Ref<Image> PlanetGenerator::get_height_image(int width) const {
	ERR_FAIL_COND_V_MSG(!sim_, Ref<Image>(), "Llamá a generate() antes de pedir mapas.");
	width = std::clamp(width, 16, 8192);
	const int height = width / 2;
	const auto heights = tp::render_height(*sim_, width, height);
	PackedByteArray bytes;
	bytes.resize(static_cast<int64_t>(heights.size() * sizeof(float)));
	std::memcpy(bytes.ptrw(), heights.data(), heights.size() * sizeof(float));
	return Image::create_from_data(width, height, false, Image::FORMAT_RF, bytes);
}

PackedVector3Array PlanetGenerator::get_river_segments() const {
	PackedVector3Array out;
	ERR_FAIL_COND_V_MSG(!sim_, out, "Llamá a generate() antes de pedir ríos.");
	const tp::CubeSphere &grid = *grid_;
	for (uint32_t c = 0; c < grid.cell_count(); ++c) {
		if (sim_->is_ocean(c) || sim_->discharge(c) < river_min_discharge_) {
			continue;
		}
		const uint32_t r = sim_->receiver(c);
		if (r == tp::DrainageSimulator::NO_CELL) {
			continue;
		}
		const tp::Vec3 a = grid.center(c);
		const tp::Vec3 b = grid.center(r);
		out.push_back(Vector3(a.x, a.y, a.z));
		out.push_back(Vector3(b.x, b.y, b.z));
	}
	return out;
}

Dictionary PlanetGenerator::get_stats() const {
	Dictionary d;
	if (!sim_) {
		return d;
	}
	int64_t land = 0, lake = 0, river = 0;
	double land_area = 0.0, temp_sum = 0.0, rain_sum = 0.0;
	for (uint32_t c = 0; c < grid_->cell_count(); ++c) {
		if (sim_->is_ocean(c)) {
			continue;
		}
		++land;
		if (climate_) {
			const double a = grid_->area(c);
			land_area += a;
			temp_sum += climate_->temperature(c) * a;
			rain_sum += climate_->precipitation(c) * a;
		}
		lake += sim_->lake_depth(c) > 1.0 ? 1 : 0;
		river += sim_->discharge(c) >= river_min_discharge_ ? 1 : 0;
	}
	d["cells"] = static_cast<int64_t>(grid_->cell_count());
	d["land_fraction"] = static_cast<double>(land) / grid_->cell_count();
	d["lake_cells"] = lake;
	d["river_cells"] = river;
	d["max_height_m"] = sim_->max_height();
	d["generation_ms"] = generation_ms_;
	d["climate_ms"] = climate_ms_;
	if (land_area > 0.0) {
		d["land_temperature_c"] = temp_sum / land_area;
		d["land_precipitation_mm"] = 1000.0 * rain_sum / land_area;
	}
	return d;
}

void PlanetGenerator::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_seed", "value"), &PlanetGenerator::set_seed);
	ClassDB::bind_method(D_METHOD("get_seed"), &PlanetGenerator::get_seed);
	ClassDB::bind_method(D_METHOD("set_resolution", "value"), &PlanetGenerator::set_resolution);
	ClassDB::bind_method(D_METHOD("get_resolution"), &PlanetGenerator::get_resolution);
	ClassDB::bind_method(D_METHOD("set_iterations", "value"), &PlanetGenerator::set_iterations);
	ClassDB::bind_method(D_METHOD("get_iterations"), &PlanetGenerator::get_iterations);
	ClassDB::bind_method(D_METHOD("set_ocean_fraction", "value"), &PlanetGenerator::set_ocean_fraction);
	ClassDB::bind_method(D_METHOD("get_ocean_fraction"), &PlanetGenerator::get_ocean_fraction);
	ClassDB::bind_method(D_METHOD("set_radius_km", "value"), &PlanetGenerator::set_radius_km);
	ClassDB::bind_method(D_METHOD("get_radius_km"), &PlanetGenerator::get_radius_km);
	ClassDB::bind_method(D_METHOD("set_river_min_discharge", "value"), &PlanetGenerator::set_river_min_discharge);
	ClassDB::bind_method(D_METHOD("get_river_min_discharge"), &PlanetGenerator::get_river_min_discharge);

	ClassDB::bind_method(D_METHOD("set_equator_temperature", "value"), &PlanetGenerator::set_equator_temperature);
	ClassDB::bind_method(D_METHOD("get_equator_temperature"), &PlanetGenerator::get_equator_temperature);
	ClassDB::bind_method(D_METHOD("set_pole_temperature", "value"), &PlanetGenerator::set_pole_temperature);
	ClassDB::bind_method(D_METHOD("get_pole_temperature"), &PlanetGenerator::get_pole_temperature);
	ClassDB::bind_method(D_METHOD("set_mean_precipitation", "value"), &PlanetGenerator::set_mean_precipitation);
	ClassDB::bind_method(D_METHOD("get_mean_precipitation"), &PlanetGenerator::get_mean_precipitation);

	ClassDB::bind_method(D_METHOD("generate"), &PlanetGenerator::generate);
	ClassDB::bind_method(D_METHOD("regenerate_climate"), &PlanetGenerator::regenerate_climate);
	ClassDB::bind_method(D_METHOD("is_generated"), &PlanetGenerator::is_generated);
	ClassDB::bind_method(D_METHOD("get_map", "width", "mode"), &PlanetGenerator::get_map);
	ClassDB::bind_method(D_METHOD("get_height_image", "width"), &PlanetGenerator::get_height_image);
	ClassDB::bind_method(D_METHOD("get_river_segments"), &PlanetGenerator::get_river_segments);
	ClassDB::bind_method(D_METHOD("get_temperature_image", "width"), &PlanetGenerator::get_temperature_image);
	ClassDB::bind_method(D_METHOD("get_precipitation_image", "width"), &PlanetGenerator::get_precipitation_image);
	ClassDB::bind_method(D_METHOD("get_biome_image", "width"), &PlanetGenerator::get_biome_image);
	ClassDB::bind_method(D_METHOD("get_biome_names"), &PlanetGenerator::get_biome_names);
	ClassDB::bind_method(D_METHOD("get_biome_colors"), &PlanetGenerator::get_biome_colors);
	ClassDB::bind_method(D_METHOD("get_climate_at", "direction"), &PlanetGenerator::get_climate_at);
	ClassDB::bind_method(D_METHOD("get_stats"), &PlanetGenerator::get_stats);

	ADD_PROPERTY(PropertyInfo(Variant::INT, "seed"), "set_seed", "get_seed");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "resolution", PROPERTY_HINT_RANGE, "8,1024,1"), "set_resolution", "get_resolution");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "iterations", PROPERTY_HINT_RANGE, "0,2000,1"), "set_iterations", "get_iterations");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "ocean_fraction", PROPERTY_HINT_RANGE, "0.05,0.95,0.01"), "set_ocean_fraction", "get_ocean_fraction");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "radius_km", PROPERTY_HINT_RANGE, "100,20000,1,suffix:km"), "set_radius_km", "get_radius_km");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "river_min_discharge", PROPERTY_HINT_RANGE, "1,100000,1,suffix:m³/s"), "set_river_min_discharge", "get_river_min_discharge");

	BIND_ENUM_CONSTANT(MAP_RELIEF);
	BIND_ENUM_CONSTANT(MAP_DISCHARGE);
	BIND_ENUM_CONSTANT(MAP_BASINS);
	ADD_GROUP("Clima", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "equator_temperature", PROPERTY_HINT_RANGE, "-20,45,0.1,suffix:°C"), "set_equator_temperature", "get_equator_temperature");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "pole_temperature", PROPERTY_HINT_RANGE, "-60,20,0.1,suffix:°C"), "set_pole_temperature", "get_pole_temperature");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "mean_precipitation", PROPERTY_HINT_RANGE, "0,4000,1,suffix:mm"), "set_mean_precipitation", "get_mean_precipitation");

	BIND_ENUM_CONSTANT(MAP_UPLIFT);
	BIND_ENUM_CONSTANT(MAP_TEMPERATURE);
	BIND_ENUM_CONSTANT(MAP_PRECIPITATION);
	BIND_ENUM_CONSTANT(MAP_BIOMES);
}

} // namespace godot
