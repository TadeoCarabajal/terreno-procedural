#pragma once

// Nivel de detalle y carga de chunks alrededor de la cámara.
//
// Cada cara del cubo es la raíz de un quadtree. Un nodo se divide cuando la
// cámara está más cerca que split_factor veces su lado y se vuelve a unir
// cuando se aleja (con histéresis). Todos los nodos del árbol tienen malla;
// un nodo dividido sigue visible hasta que sus cuatro hijos (o los nietos)
// están listos, y al unir se esperan la malla del padre: nunca hay huecos.
//
// Las mallas se construyen en un pool de hilos, primero las más cercanas.
// update() se llama una vez por cuadro desde el hilo principal y genera
// eventos (malla nueva, mostrar, ocultar, borrar) que la capa de Godot
// aplica. Al editar, solo se rearman los nodos cuya caja toca la edición y
// cuyo vóxel es lo bastante chico para que se vea.

#include "tp/chunk_mesher.h"
#include "tp/terrain_field.h"
#include "tp/thread_pool.h"

#include <array>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace tp {

struct StreamerSettings {
	double split_factor = 1.5;
	int max_depth = 18; // con cells = 32 y el radio de la Tierra: vóxel de ~1,2 m
	int threads = 0; // 0: núcleos - 1
	int max_jobs_in_flight = 0; // 0: 3 por hilo
	bool horizon_culling = true; // no mostrar lo que tapa la curvatura del planeta
	ChunkSettings chunk;
};

struct StreamEvent {
	enum Kind { MESH, SHOW, HIDE, REMOVE };
	Kind kind = MESH;
	uint64_t id = 0;
	int depth = 0;
	std::shared_ptr<const ChunkMesh> mesh; // solo en MESH
};

struct StreamerStats {
	size_t nodes = 0;
	size_t visible = 0;
	size_t behind_horizon = 0;
	size_t in_flight = 0;
	size_t queued = 0; // nodos que esperan malla
	size_t triangles = 0; // visibles
	double last_build_ms = 0.0; // promedio móvil por chunk
	int deepest_visible = 0;
	std::array<int, 25> visible_by_depth{};
};

class TerrainStreamer {
public:
	TerrainStreamer(std::shared_ptr<const TerrainSource> source, const StreamerSettings &settings);
	~TerrainStreamer();

	// camera: posición en coordenadas del planeta (m).
	void update(const Vec3 &camera);
	std::vector<StreamEvent> take_events();

	void add_edit(const TerrainEdit &edit);
	void set_edits(EditList edits);
	std::shared_ptr<const EditList> edits() const { return edits_; }

	// Reemplaza la fuente (por ejemplo, ríos recalculados) y rearma los nodos
	// que tocan alguna de las regiones (centro, radio en m).
	void set_source(std::shared_ptr<const TerrainSource> source, const std::vector<std::pair<Vec3, double>> &regions);
	std::shared_ptr<const TerrainSource> source() const { return source_; }

	const StreamerSettings &settings() const { return settings_; }
	StreamerStats stats() const;
	// ¿Hay una malla del máximo detalle visible en esta dirección?
	bool is_detailed_at(const Vec3 &world) const;
	// Id y profundidad del nodo visible que cubre una dirección (0 si ninguno).
	uint64_t visible_node_at(const Vec3 &world, int *depth = nullptr) const;
	// Sin trabajos pendientes ni nodos por construir.
	bool is_idle() const;

private:
	struct Node {
		ChunkKey key;
		uint64_t id = 0;
		Node *parent = nullptr;
		std::array<std::unique_ptr<Node>, 4> children;
		bool split = false;
		std::shared_ptr<const ChunkMesh> mesh;
		std::shared_ptr<const ColumnData> columns;
		uint32_t wanted = 1; // versión pedida
		uint32_t built = 0; // versión de la malla actual (0: sin malla)
		uint32_t columns_from = 0; // versiones anteriores tienen alturas viejas
		bool in_flight = false;
		bool visible = false;
		bool coverable = false;
		bool hidden = false; // detrás del horizonte
		Vec3 bmin, bmax;
		double edge = 0.0; // m
		double distance = 0.0; // a la cámara, del último update
		bool ready() const { return built > 0; }
	};

	struct Result {
		uint64_t id;
		uint32_t version;
		std::shared_ptr<const ChunkMesh> mesh;
	};

	std::unique_ptr<Node> make_node(const ChunkKey &key, Node *parent);
	void estimate_bounds(Node &n) const;
	bool behind_horizon(const Node &n, const Vec3 &camera) const;
	void refine(Node &n, const Vec3 &camera);
	void remove_children(Node &n);
	bool compute_coverable(Node &n);
	void assign_visibility(Node &n, bool parent_shown);
	void set_visible(Node &n, bool v);
	void collect(Node &n, std::vector<Node *> &out);
	void dispatch(const Vec3 &camera);
	template <typename F>
	void for_each(Node &n, F &&f);

	std::shared_ptr<const TerrainSource> source_;
	std::shared_ptr<const EditList> edits_;
	StreamerSettings settings_;
	std::array<std::unique_ptr<Node>, 6> roots_;
	std::unordered_map<uint64_t, Node *> by_id_;
	uint64_t next_id_ = 1;
	std::vector<StreamEvent> events_;
	size_t in_flight_ = 0;
	double avg_build_ms_ = 0.0;

	std::mutex results_mutex_;
	std::vector<Result> results_;

	// El pool va al final: se destruye primero y espera a sus hilos antes de
	// que desaparezcan los miembros que usan las tareas.
	std::unique_ptr<ThreadPool> pool_;
};

} // namespace tp
