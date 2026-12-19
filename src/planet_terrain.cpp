#include "planet_terrain.h"

#include <godot_cpp/classes/array_mesh.hpp>
#include <godot_cpp/classes/character_body3d.hpp>
#include <godot_cpp/classes/concave_polygon_shape3d.hpp>
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/geometry_instance3d.hpp>
#include <godot_cpp/classes/mesh.hpp>
#include <godot_cpp/classes/scene_tree.hpp>
#include <godot_cpp/classes/time.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/packed_color_array.hpp>
#include <godot_cpp/variant/packed_int32_array.hpp>
#include <godot_cpp/variant/typed_array.hpp>
#include <godot_cpp/variant/utility_functions.hpp>

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace godot {

namespace {

constexpr double PI = 3.14159265358979323846;

// Rotación mínima que lleva la dirección unitaria a hasta b (Rodrigues).
tp::Vec3 rotate_between(const tp::Vec3 &v, const tp::Vec3 &a, const tp::Vec3 &b) {
	const tp::Vec3 axis = a.cross(b);
	const double s = axis.length();
	const double c = a.dot(b);
	if (s < 1e-15) {
		return v;
	}
	const tp::Vec3 k = axis / s;
	return v * c + k.cross(v) * s + k * (k.dot(v) * (1.0 - c));
}

} // namespace

PlanetTerrain::~PlanetTerrain() {
	streamer_.reset();
}

// --- Marco de la escena (origen flotante) -----------------------------------

tp::Vec3 PlanetTerrain::scene_to_planet_dir(const Vector3 &v) const {
	return axis_x_ * v.x + axis_y_ * v.y + axis_z_ * v.z;
}

tp::Vec3 PlanetTerrain::scene_to_planet(const Vector3 &p) const {
	return origin_ + scene_to_planet_dir(p);
}

Vector3 PlanetTerrain::planet_to_scene_dir(const tp::Vec3 &v) const {
	return Vector3(static_cast<real_t>(v.dot(axis_x_)), static_cast<real_t>(v.dot(axis_y_)),
			static_cast<real_t>(v.dot(axis_z_)));
}

Vector3 PlanetTerrain::planet_to_scene(const tp::Vec3 &p) const {
	return planet_to_scene_dir(p - origin_);
}

Transform3D PlanetTerrain::chunk_transform(const tp::Vec3 &origin) const {
	Basis b;
	b.rows[0] = Vector3(axis_x_.x, axis_x_.y, axis_x_.z);
	b.rows[1] = Vector3(axis_y_.x, axis_y_.y, axis_y_.z);
	b.rows[2] = Vector3(axis_z_.x, axis_z_.y, axis_z_.z);
	// La resta se hace en double: los chunks cercanos quedan con posiciones chicas.
	return Transform3D(b, planet_to_scene(origin));
}

void PlanetTerrain::set_frame(const tp::Vec3 &origin, const tp::Vec3 &north_hint) {
	origin_ = origin;
	axis_y_ = origin.normalized();
	// -Z de la escena apunta al norte (o a la pista dada).
	tp::Vec3 north = north_hint - axis_y_ * north_hint.dot(axis_y_);
	if (north.length() < 1e-6) {
		north = tp::Vec3(1, 0, 0) - axis_y_ * axis_y_.x;
	}
	north = north.normalized();
	axis_z_ = -north;
	axis_x_ = axis_y_.cross(axis_z_);
}

void PlanetTerrain::rebase(const tp::Vec3 &new_origin) {
	const tp::Vec3 old_origin = origin_;
	const tp::Vec3 ox = axis_x_, oy = axis_y_, oz = axis_z_;
	const tp::Vec3 up = new_origin.normalized();
	axis_x_ = rotate_between(ox, oy, up).normalized();
	axis_z_ = rotate_between(oz, oy, up).normalized();
	axis_y_ = up;
	origin_ = new_origin;

	// Transformación escena vieja -> escena nueva.
	Basis m;
	const tp::Vec3 nx = axis_x_, ny = axis_y_, nz = axis_z_;
	m.rows[0] = Vector3(nx.dot(ox), nx.dot(oy), nx.dot(oz));
	m.rows[1] = Vector3(ny.dot(ox), ny.dot(oy), ny.dot(oz));
	m.rows[2] = Vector3(nz.dot(ox), nz.dot(oy), nz.dot(oz));
	const Transform3D shift(m, planet_to_scene(old_origin));

	std::unordered_set<Node3D *> moved;
	auto move = [&](Node3D *n) {
		if (!n || moved.count(n)) {
			return;
		}
		moved.insert(n);
		n->set_global_transform(shift * n->get_global_transform());
		if (CharacterBody3D *body = Object::cast_to<CharacterBody3D>(n)) {
			body->set_velocity(m.xform(body->get_velocity()));
		}
	};
	move(focus_node());
	if (is_inside_tree()) {
		TypedArray<Node> group = get_tree()->get_nodes_in_group("floating_origin");
		for (int64_t i = 0; i < group.size(); ++i) {
			move(Object::cast_to<Node3D>(group[i]));
		}
	}
	for (auto &[id, view] : views_) {
		const Transform3D t = chunk_transform(view.origin);
		if (view.mesh) {
			view.mesh->set_transform(t);
		}
		if (view.body) {
			view.body->set_transform(t);
		}
	}
	++rebase_count_;
	emit_signal("origin_shifted", shift);
}

Node3D *PlanetTerrain::focus_node() const {
	if (focus_path_.is_empty() || !is_inside_tree()) {
		return nullptr;
	}
	return Object::cast_to<Node3D>(get_node_or_null(focus_path_));
}

// --- Ciclo de vida -----------------------------------------------------------

void PlanetTerrain::start(const Vector3 &direction) {
	stop();
	ERR_FAIL_COND_MSG(generator_.is_null() || !generator_->is_generated(),
			"PlanetTerrain: asigná un PlanetGenerator ya generado antes de start().");
	grid_ = generator_->grid_ptr();
	drainage_ = generator_->drainage_ptr();
	climate_ = generator_->climate_ptr();

	tp::TerrainParams params;
	params.seed = static_cast<uint64_t>(generator_->get_seed());
	params.detail_scale = detail_scale_;
	params.river_min_discharge = river_min_discharge_;
	auto source = std::make_shared<tp::TerrainSource>(grid_, *drainage_, climate_.get(), params);

	tp::Vec3 dir(direction.x, direction.y, direction.z);
	dir = dir.length() > 0.0 ? dir.normalized() : source->find_spawn_direction();
	std::vector<tp::RiverSegment> rivers;
	const double voxel = tp::chunk_voxel_size(source->radius(), max_depth_, 32);
	source->gather_rivers(dir, 100.0, voxel, rivers);
	const double ground = source->column(dir, voxel, rivers).height;
	set_frame(dir * (source->radius() + std::max(ground, 0.0)), tp::Vec3(0, 1, 0));
	set_global_transform(Transform3D());

	tp::StreamerSettings settings;
	settings.split_factor = split_factor_;
	settings.max_depth = std::clamp(max_depth_, 4, 22);
	settings.threads = threads_;
	streamer_ = std::make_unique<tp::TerrainStreamer>(source, settings);
	set_process(true);
}

void PlanetTerrain::stop() {
	streamer_.reset();
	pending_.clear();
	for (auto &[id, view] : views_) {
		if (view.mesh) {
			view.mesh->queue_free();
		}
		if (view.body) {
			view.body->queue_free();
		}
	}
	views_.clear();
}

void PlanetTerrain::_exit_tree() {
	stop();
}

void PlanetTerrain::_process(double delta) {
	(void)delta;
	if (!streamer_ || Engine::get_singleton()->is_editor_hint()) {
		return;
	}
	Node3D *focus = focus_node();
	Vector3 fpos = focus ? focus->get_global_position() : Vector3();
	if (focus && fpos.length() > rebase_distance_) {
		rebase(scene_to_planet(fpos));
		fpos = focus->get_global_position();
	}
	streamer_->update(scene_to_planet(fpos));
	for (tp::StreamEvent &e : streamer_->take_events()) {
		pending_.push_back(std::move(e));
	}
	// Las mallas nuevas se suben con un presupuesto por cuadro; los cambios de
	// visibilidad que vienen detrás se aplican en el mismo orden, así nunca se
	// oculta un padre antes de que sus hijos tengan malla en Godot.
	const uint64_t t0 = Time::get_singleton()->get_ticks_usec();
	while (!pending_.empty()) {
		const double elapsed_ms = (Time::get_singleton()->get_ticks_usec() - t0) / 1000.0;
		if (pending_.front().kind == tp::StreamEvent::MESH && elapsed_ms > mesh_budget_ms_) {
			break;
		}
		apply_event(pending_.front());
		pending_.pop_front();
	}
}

// --- Eventos del streamer ----------------------------------------------------

void PlanetTerrain::apply_event(const tp::StreamEvent &e) {
	switch (e.kind) {
		case tp::StreamEvent::MESH: {
			ChunkView &view = views_[e.id];
			view.depth = e.depth;
			apply_mesh(view, e);
			break;
		}
		case tp::StreamEvent::SHOW:
		case tp::StreamEvent::HIDE: {
			ChunkView &view = views_[e.id];
			view.depth = e.depth;
			apply_visibility(view, e.kind == tp::StreamEvent::SHOW);
			break;
		}
		case tp::StreamEvent::REMOVE:
			remove_view(e.id);
			break;
	}
}

void PlanetTerrain::apply_visibility(ChunkView &view, bool visible) {
	view.visible = visible;
	if (view.mesh) {
		view.mesh->set_visible(visible);
	}
	if (view.shape) {
		view.shape->set_disabled(!visible);
	}
}

void PlanetTerrain::remove_view(uint64_t id) {
	auto it = views_.find(id);
	if (it == views_.end()) {
		return;
	}
	if (it->second.mesh) {
		it->second.mesh->queue_free();
	}
	if (it->second.body) {
		it->second.body->queue_free();
	}
	views_.erase(it);
}

void PlanetTerrain::apply_mesh(ChunkView &view, const tp::StreamEvent &e) {
	const tp::ChunkMesh &m = *e.mesh;
	view.origin = m.origin;
	const Transform3D xf = chunk_transform(m.origin);

	Ref<ArrayMesh> mesh;
	mesh.instantiate();
	auto add_surface = [&](const tp::MeshBuffers &b, const Ref<Material> &material) {
		if (b.empty()) {
			return;
		}
		const int64_t nv = static_cast<int64_t>(b.vertex_count());
		PackedVector3Array vertices, normals;
		PackedColorArray colors;
		PackedInt32Array indices;
		vertices.resize(nv);
		normals.resize(nv);
		colors.resize(nv);
		indices.resize(static_cast<int64_t>(b.indices.size()));
		Vector3 *vw = vertices.ptrw();
		Vector3 *nw = normals.ptrw();
		Color *cw = colors.ptrw();
		for (int64_t i = 0; i < nv; ++i) {
			vw[i] = Vector3(b.positions[i * 3], b.positions[i * 3 + 1], b.positions[i * 3 + 2]);
			nw[i] = Vector3(b.normals[i * 3], b.normals[i * 3 + 1], b.normals[i * 3 + 2]);
			cw[i] = Color(b.colors[i * 4], b.colors[i * 4 + 1], b.colors[i * 4 + 2], b.colors[i * 4 + 3]);
		}
		int32_t *iw = indices.ptrw();
		for (size_t i = 0; i < b.indices.size(); ++i) {
			iw[i] = static_cast<int32_t>(b.indices[i]);
		}
		Array arrays;
		arrays.resize(Mesh::ARRAY_MAX);
		arrays[Mesh::ARRAY_VERTEX] = vertices;
		arrays[Mesh::ARRAY_NORMAL] = normals;
		arrays[Mesh::ARRAY_COLOR] = colors;
		arrays[Mesh::ARRAY_INDEX] = indices;
		mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays);
		if (material.is_valid()) {
			mesh->surface_set_material(mesh->get_surface_count() - 1, material);
		}
	};
	add_surface(m.terrain, terrain_material_);
	add_surface(m.water, water_material_);

	if (!view.mesh) {
		view.mesh = memnew(MeshInstance3D);
		// Los chunks enormes y lejanos no proyectan sombra (costaría mucho).
		if (e.depth + 8 < max_depth_) {
			view.mesh->set_cast_shadows_setting(GeometryInstance3D::SHADOW_CASTING_SETTING_OFF);
		}
		add_child(view.mesh);
	}
	view.mesh->set_mesh(mesh->get_surface_count() > 0 ? Ref<Mesh>(mesh) : Ref<Mesh>());
	view.mesh->set_transform(xf);
	view.mesh->set_visible(view.visible);

	// Colisión solo en el máximo detalle (alrededor del jugador).
	const bool wants_collision = collision_enabled_ && streamer_ && e.depth >= streamer_->settings().max_depth &&
			!m.terrain.empty();
	if (wants_collision) {
		PackedVector3Array faces;
		faces.resize(static_cast<int64_t>(m.terrain.indices.size()));
		Vector3 *fw = faces.ptrw();
		for (size_t i = 0; i < m.terrain.indices.size(); ++i) {
			const uint32_t v = m.terrain.indices[i];
			fw[i] = Vector3(m.terrain.positions[v * 3], m.terrain.positions[v * 3 + 1], m.terrain.positions[v * 3 + 2]);
		}
		Ref<ConcavePolygonShape3D> shape;
		shape.instantiate();
		shape->set_faces(faces);
		if (!view.body) {
			view.body = memnew(StaticBody3D);
			view.shape = memnew(CollisionShape3D);
			view.body->add_child(view.shape);
			add_child(view.body);
		}
		view.shape->set_shape(shape);
		view.shape->set_disabled(!view.visible);
		view.body->set_transform(xf);
	} else if (view.body) {
		view.body->queue_free();
		view.body = nullptr;
		view.shape = nullptr;
	}
}

// --- Consultas y edición -----------------------------------------------------

double PlanetTerrain::get_voxel_size() const {
	const double radius = grid_ ? grid_->radius() : 6371000.0;
	const int depth = streamer_ ? streamer_->settings().max_depth : max_depth_;
	return tp::chunk_voxel_size(radius, depth, 32);
}

Dictionary PlanetTerrain::edit(const Vector3 &scene_position, double radius, bool add) {
	Dictionary result;
	ERR_FAIL_COND_V_MSG(!streamer_, result, "PlanetTerrain: llamá a start() antes de editar.");
	radius = std::clamp(radius, 0.25, 20000.0);
	const tp::Vec3 center = scene_to_planet(scene_position);
	auto source = streamer_->source();
	const bool touched = source->touches_river(center, radius);
	streamer_->add_edit(tp::TerrainEdit{ center, radius, add });
	result["touched_river"] = touched;
	result["rerouted_cells"] = 0;
	result["basin_cells"] = 0;
	if (!touched || !drainage_) {
		return result;
	}

	// La edición toca un cauce: se lleva su volumen a la altura de la celda
	// macro y se recalcula el drenaje de esa subcuenca (y de las vecinas).
	++river_recalcs_;
	const uint32_t cell = grid_->locate(center);
	const double volume = 0.5 * (4.0 / 3.0) * PI * radius * radius * radius;
	drainage_->adjust_height(cell, (add ? volume : -volume) / grid_->area(cell));
	const tp::DrainageSimulator::FlowChange change = drainage_->recompute_flow_local({ cell });
	result["basin_cells"] = static_cast<int64_t>(change.region.size());
	result["rerouted_cells"] = static_cast<int64_t>(change.receiver_changed.size());
	if (change.receiver_changed.empty() && change.discharge_changed.empty()) {
		return result; // el río sigue por el mismo camino: no hay que remallar nada más
	}

	// Cambió el recorrido o el caudal: nueva red de ríos y remallado de los
	// chunks por donde pasaban o pasan ahora los tramos afectados.
	++reroutes_;
	auto updated = source->with_rivers(*drainage_);
	std::vector<std::pair<tp::Vec3, double>> regions;
	const double spacing = std::sqrt(4.0 * PI * grid_->radius() * grid_->radius() / grid_->cell_count());
	const double reach = 1.6 * spacing + std::max(source->max_river_reach(), updated->max_river_reach());
	std::vector<uint32_t> cells = change.receiver_changed;
	cells.insert(cells.end(), change.discharge_changed.begin(), change.discharge_changed.end());
	for (const uint32_t c : cells) {
		regions.emplace_back(grid_->center(c) * grid_->radius(), reach);
	}
	streamer_->set_source(updated, regions);
	return result;
}

Dictionary PlanetTerrain::raycast(const Vector3 &from, const Vector3 &direction, double max_distance) const {
	Dictionary d;
	d["hit"] = false;
	if (!streamer_) {
		return d;
	}
	const tp::RayHit hit = tp::raycast_terrain(*streamer_->source(), *streamer_->edits(), scene_to_planet(from),
			scene_to_planet_dir(direction), std::clamp(max_distance, 1.0, 20000.0), get_voxel_size());
	d["hit"] = hit.hit;
	if (hit.hit) {
		d["position"] = planet_to_scene(hit.position);
		d["normal"] = planet_to_scene_dir(hit.normal);
		d["distance"] = hit.distance;
	}
	return d;
}

double PlanetTerrain::get_ground_height(const Vector3 &scene_position) const {
	if (!streamer_) {
		return 0.0;
	}
	const tp::Vec3 dir = scene_to_planet(scene_position).normalized();
	const double voxel = get_voxel_size();
	std::vector<tp::RiverSegment> rivers;
	streamer_->source()->gather_rivers(dir, 10.0, voxel, rivers);
	return streamer_->source()->column(dir, voxel, rivers).height;
}

Dictionary PlanetTerrain::get_location(const Vector3 &scene_position) const {
	Dictionary d;
	if (!streamer_) {
		return d;
	}
	const tp::Vec3 p = scene_to_planet(scene_position);
	const tp::Vec3 dir = p.normalized();
	d["latitude"] = std::asin(std::clamp(dir.y, -1.0, 1.0)) * 180.0 / PI;
	d["longitude"] = std::atan2(dir.z, dir.x) * 180.0 / PI;
	d["altitude"] = p.length() - grid_->radius();
	if (generator_.is_valid() && generator_->is_generated()) {
		Dictionary climate = generator_->get_climate_at(Vector3(dir.x, dir.y, dir.z));
		Array keys = climate.keys();
		for (int64_t i = 0; i < keys.size(); ++i) {
			if (String(keys[i]) != "height") {
				d[keys[i]] = climate[keys[i]];
			}
		}
	}
	return d;
}

bool PlanetTerrain::is_ready_at(const Vector3 &scene_position) const {
	if (!streamer_) {
		return false;
	}
	int depth = 0;
	const uint64_t id = streamer_->visible_node_at(scene_to_planet(scene_position), &depth);
	if (id == 0 || depth < streamer_->settings().max_depth) {
		return false;
	}
	auto it = views_.find(id);
	return it != views_.end() && it->second.visible && (it->second.body != nullptr || !collision_enabled_);
}

bool PlanetTerrain::is_idle() const {
	return streamer_ && streamer_->is_idle() && pending_.empty();
}

Dictionary PlanetTerrain::get_stats() const {
	Dictionary d;
	if (!streamer_) {
		return d;
	}
	const tp::StreamerStats s = streamer_->stats();
	d["nodes"] = static_cast<int64_t>(s.nodes);
	d["visible"] = static_cast<int64_t>(s.visible);
	d["in_flight"] = static_cast<int64_t>(s.in_flight);
	d["queued"] = static_cast<int64_t>(s.queued);
	d["triangles"] = static_cast<int64_t>(s.triangles);
	d["build_ms"] = s.last_build_ms;
	d["deepest"] = s.deepest_visible;
	d["pending_events"] = static_cast<int64_t>(pending_.size());
	d["edits"] = static_cast<int64_t>(streamer_->edits()->size());
	d["rebases"] = rebase_count_;
	d["river_recalcs"] = river_recalcs_;
	d["reroutes"] = reroutes_;
	d["voxel"] = get_voxel_size();
	return d;
}

void PlanetTerrain::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_generator", "value"), &PlanetTerrain::set_generator);
	ClassDB::bind_method(D_METHOD("get_generator"), &PlanetTerrain::get_generator);
	ClassDB::bind_method(D_METHOD("set_focus_path", "value"), &PlanetTerrain::set_focus_path);
	ClassDB::bind_method(D_METHOD("get_focus_path"), &PlanetTerrain::get_focus_path);
	ClassDB::bind_method(D_METHOD("set_lod_split_factor", "value"), &PlanetTerrain::set_lod_split_factor);
	ClassDB::bind_method(D_METHOD("get_lod_split_factor"), &PlanetTerrain::get_lod_split_factor);
	ClassDB::bind_method(D_METHOD("set_max_depth", "value"), &PlanetTerrain::set_max_depth);
	ClassDB::bind_method(D_METHOD("get_max_depth"), &PlanetTerrain::get_max_depth);
	ClassDB::bind_method(D_METHOD("set_threads", "value"), &PlanetTerrain::set_threads);
	ClassDB::bind_method(D_METHOD("get_threads"), &PlanetTerrain::get_threads);
	ClassDB::bind_method(D_METHOD("set_rebase_distance", "value"), &PlanetTerrain::set_rebase_distance);
	ClassDB::bind_method(D_METHOD("get_rebase_distance"), &PlanetTerrain::get_rebase_distance);
	ClassDB::bind_method(D_METHOD("set_collision_enabled", "value"), &PlanetTerrain::set_collision_enabled);
	ClassDB::bind_method(D_METHOD("get_collision_enabled"), &PlanetTerrain::get_collision_enabled);
	ClassDB::bind_method(D_METHOD("set_mesh_budget_ms", "value"), &PlanetTerrain::set_mesh_budget_ms);
	ClassDB::bind_method(D_METHOD("get_mesh_budget_ms"), &PlanetTerrain::get_mesh_budget_ms);
	ClassDB::bind_method(D_METHOD("set_terrain_material", "value"), &PlanetTerrain::set_terrain_material);
	ClassDB::bind_method(D_METHOD("get_terrain_material"), &PlanetTerrain::get_terrain_material);
	ClassDB::bind_method(D_METHOD("set_water_material", "value"), &PlanetTerrain::set_water_material);
	ClassDB::bind_method(D_METHOD("get_water_material"), &PlanetTerrain::get_water_material);
	ClassDB::bind_method(D_METHOD("set_detail_scale", "value"), &PlanetTerrain::set_detail_scale);
	ClassDB::bind_method(D_METHOD("get_detail_scale"), &PlanetTerrain::get_detail_scale);
	ClassDB::bind_method(D_METHOD("set_river_min_discharge", "value"), &PlanetTerrain::set_river_min_discharge);
	ClassDB::bind_method(D_METHOD("get_river_min_discharge"), &PlanetTerrain::get_river_min_discharge);

	ClassDB::bind_method(D_METHOD("start", "direction"), &PlanetTerrain::start, DEFVAL(Vector3()));
	ClassDB::bind_method(D_METHOD("stop"), &PlanetTerrain::stop);
	ClassDB::bind_method(D_METHOD("is_running"), &PlanetTerrain::is_running);
	ClassDB::bind_method(D_METHOD("edit", "scene_position", "radius", "add"), &PlanetTerrain::edit);
	ClassDB::bind_method(D_METHOD("raycast", "from", "direction", "max_distance"), &PlanetTerrain::raycast, DEFVAL(500.0));
	ClassDB::bind_method(D_METHOD("get_ground_height", "scene_position"), &PlanetTerrain::get_ground_height);
	ClassDB::bind_method(D_METHOD("get_location", "scene_position"), &PlanetTerrain::get_location);
	ClassDB::bind_method(D_METHOD("is_ready_at", "scene_position"), &PlanetTerrain::is_ready_at);
	ClassDB::bind_method(D_METHOD("is_idle"), &PlanetTerrain::is_idle);
	ClassDB::bind_method(D_METHOD("get_stats"), &PlanetTerrain::get_stats);
	ClassDB::bind_method(D_METHOD("get_voxel_size"), &PlanetTerrain::get_voxel_size);

	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "generator", PROPERTY_HINT_RESOURCE_TYPE, "PlanetGenerator"), "set_generator", "get_generator");
	ADD_PROPERTY(PropertyInfo(Variant::NODE_PATH, "focus_path", PROPERTY_HINT_NODE_PATH_VALID_TYPES, "Node3D"), "set_focus_path", "get_focus_path");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lod_split_factor", PROPERTY_HINT_RANGE, "1,6,0.05"), "set_lod_split_factor", "get_lod_split_factor");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "max_depth", PROPERTY_HINT_RANGE, "4,22,1"), "set_max_depth", "get_max_depth");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "threads", PROPERTY_HINT_RANGE, "0,64,1"), "set_threads", "get_threads");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rebase_distance", PROPERTY_HINT_RANGE, "16,100000,1,suffix:m"), "set_rebase_distance", "get_rebase_distance");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "collision_enabled"), "set_collision_enabled", "get_collision_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "mesh_budget_ms", PROPERTY_HINT_RANGE, "0.5,50,0.5,suffix:ms"), "set_mesh_budget_ms", "get_mesh_budget_ms");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "detail_scale", PROPERTY_HINT_RANGE, "0,4,0.05"), "set_detail_scale", "get_detail_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "river_min_discharge", PROPERTY_HINT_RANGE, "0.1,10000,0.1,suffix:m³/s"), "set_river_min_discharge", "get_river_min_discharge");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "terrain_material", PROPERTY_HINT_RESOURCE_TYPE, "Material"), "set_terrain_material", "get_terrain_material");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "water_material", PROPERTY_HINT_RESOURCE_TYPE, "Material"), "set_water_material", "get_water_material");

	ADD_SIGNAL(MethodInfo("origin_shifted", PropertyInfo(Variant::TRANSFORM3D, "transform")));
}

} // namespace godot
