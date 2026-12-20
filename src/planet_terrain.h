#pragma once

// Nodo de Godot que muestra el planeta en 3D con Surface Nets y permite
// editarlo en tiempo real.
//
// Origen flotante: Godot usa float de 32 bits y en un planeta del tamaño de
// la Tierra eso da errores de medio metro. Por eso el nodo guarda en double
// un origen (un punto del planeta) y una orientación tal que la vertical del
// lugar es +Y en la escena. Cuando el nodo de foco (jugador o cámara) se aleja
// más de rebase_distance del origen, el origen se mueve hasta él, se corrige
// la orientación y se mueven los nodos del grupo "floating_origin" (y el de
// foco). Así la escena siempre trabaja cerca de (0, 0, 0), con +Y hacia arriba
// y la gravedad de Godot (-Y) apuntando al centro del planeta.

#include "planet_generator.h"

#include "tp/terrain_streamer.h"

#include <godot_cpp/classes/collision_shape3d.hpp>
#include <godot_cpp/classes/material.hpp>
#include <godot_cpp/classes/mesh_instance3d.hpp>
#include <godot_cpp/classes/node3d.hpp>
#include <godot_cpp/classes/static_body3d.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/node_path.hpp>

#include <deque>
#include <memory>
#include <unordered_map>

namespace godot {

class PlanetTerrain : public Node3D {
	GDCLASS(PlanetTerrain, Node3D)

public:
	PlanetTerrain() = default;
	~PlanetTerrain() override;

	void set_generator(const Ref<PlanetGenerator> &value) { generator_ = value; }
	Ref<PlanetGenerator> get_generator() const { return generator_; }
	void set_focus_path(const NodePath &value) { focus_path_ = value; }
	NodePath get_focus_path() const { return focus_path_; }
	void set_lod_split_factor(double value) { split_factor_ = value; }
	double get_lod_split_factor() const { return split_factor_; }
	void set_max_depth(int value) { max_depth_ = value; }
	int get_max_depth() const { return max_depth_; }
	void set_threads(int value) { threads_ = value; }
	int get_threads() const { return threads_; }
	void set_rebase_distance(double value) { rebase_distance_ = value; }
	double get_rebase_distance() const { return rebase_distance_; }
	void set_collision_enabled(bool value) { collision_enabled_ = value; }
	bool get_collision_enabled() const { return collision_enabled_; }
	void set_mesh_budget_ms(double value) { mesh_budget_ms_ = value; }
	double get_mesh_budget_ms() const { return mesh_budget_ms_; }
	void set_terrain_material(const Ref<Material> &value) { terrain_material_ = value; }
	Ref<Material> get_terrain_material() const { return terrain_material_; }
	void set_water_material(const Ref<Material> &value) { water_material_ = value; }
	Ref<Material> get_water_material() const { return water_material_; }
	void set_detail_scale(double value) { detail_scale_ = value; }
	double get_detail_scale() const { return detail_scale_; }
	void set_river_min_discharge(double value) { river_min_discharge_ = value; }
	double get_river_min_discharge() const { return river_min_discharge_; }

	// Arranca el streaming. direction: punto del planeta (desde el centro)
	// donde poner el origen; Vector3() elige un lugar junto a un río.
	void start(const Vector3 &direction);
	void stop();
	bool is_running() const { return streamer_ != nullptr; }

	// Edita una esfera (posición en la escena). Devuelve touched_river (la
	// edición tocó un cauce y se recalculó su subcuenca), rerouted_cells
	// (celdas cuyo río cambió de camino) y basin_cells (celdas recalculadas).
	Dictionary edit(const Vector3 &scene_position, double radius, bool add);
	// Rayo contra el terreno (incluye ediciones). hit, position, normal, distance.
	Dictionary raycast(const Vector3 &from, const Vector3 &direction, double max_distance) const;
	// Altura del terreno (m sobre el nivel del mar) bajo una posición de la escena.
	double get_ground_height(const Vector3 &scene_position) const;
	// latitude, longitude (grados), altitude (m sobre el mar) y el clima del lugar.
	Dictionary get_location(const Vector3 &scene_position) const;
	// ¿Ya está la malla de máximo detalle (con colisión) bajo esta posición?
	bool is_ready_at(const Vector3 &scene_position) const;
	bool is_idle() const;
	Dictionary get_stats() const;
	double get_voxel_size() const;

protected:
	static void _bind_methods();

public:
	void _process(double delta) override;
	void _exit_tree() override;

private:
	struct ChunkView {
		MeshInstance3D *mesh = nullptr;
		StaticBody3D *body = nullptr;
		CollisionShape3D *shape = nullptr;
		tp::Vec3 origin;
		bool visible = false;
		int depth = 0;
	};

	tp::Vec3 scene_to_planet(const Vector3 &p) const;
	tp::Vec3 scene_to_planet_dir(const Vector3 &v) const;
	Vector3 planet_to_scene(const tp::Vec3 &p) const;
	Vector3 planet_to_scene_dir(const tp::Vec3 &v) const;
	Transform3D chunk_transform(const tp::Vec3 &origin) const;
	void set_frame(const tp::Vec3 &origin, const tp::Vec3 &north_hint);
	void rebase(const tp::Vec3 &new_origin);
	void apply_event(const tp::StreamEvent &e);
	void apply_mesh(ChunkView &view, const tp::StreamEvent &e);
	void apply_visibility(ChunkView &view, bool visible);
	void remove_view(uint64_t id);
	Node3D *focus_node() const;

	Ref<PlanetGenerator> generator_;
	NodePath focus_path_;
	double split_factor_ = 1.5;
	int max_depth_ = 18;
	int threads_ = 0;
	double rebase_distance_ = 512.0;
	bool collision_enabled_ = true;
	double mesh_budget_ms_ = 6.0;
	double detail_scale_ = 1.0;
	double river_min_discharge_ = 10.0;
	Ref<Material> terrain_material_;
	Ref<Material> water_material_;

	std::shared_ptr<tp::CubeSphere> grid_;
	std::shared_ptr<tp::DrainageSimulator> drainage_;
	std::shared_ptr<tp::ClimateSimulator> climate_;
	std::unique_ptr<tp::TerrainStreamer> streamer_;
	std::deque<tp::StreamEvent> pending_;
	std::unordered_map<uint64_t, ChunkView> views_;

	// Marco de la escena: origen (m, planeta) y ejes de la escena expresados
	// en coordenadas del planeta (filas de la rotación planeta -> escena).
	tp::Vec3 origin_;
	tp::Vec3 axis_x_{ 1, 0, 0 }, axis_y_{ 0, 1, 0 }, axis_z_{ 0, 0, 1 };
	int rebase_count_ = 0;
	int river_recalcs_ = 0;
	int reroutes_ = 0;
};

} // namespace godot
