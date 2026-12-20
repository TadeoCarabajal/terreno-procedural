#include "tp/terrain_streamer.h"

#include <algorithm>
#include <cmath>

namespace tp {

namespace {

double box_distance(const Vec3 &p, const Vec3 &bmin, const Vec3 &bmax) {
	const double dx = std::max({ bmin.x - p.x, 0.0, p.x - bmax.x });
	const double dy = std::max({ bmin.y - p.y, 0.0, p.y - bmax.y });
	const double dz = std::max({ bmin.z - p.z, 0.0, p.z - bmax.z });
	return std::sqrt(dx * dx + dy * dy + dz * dz);
}

} // namespace

TerrainStreamer::TerrainStreamer(std::shared_ptr<const TerrainSource> source, const StreamerSettings &settings) :
		source_(std::move(source)), edits_(std::make_shared<EditList>()), settings_(settings) {
	settings_.max_depth = std::clamp(settings_.max_depth, 0, 24);
	settings_.split_factor = std::max(1.0, settings_.split_factor);
	pool_ = std::make_unique<ThreadPool>(settings_.threads);
	if (settings_.max_jobs_in_flight <= 0) {
		settings_.max_jobs_in_flight = 3 * pool_->thread_count();
	}
	for (int f = 0; f < 6; ++f) {
		ChunkKey key;
		key.face = static_cast<uint8_t>(f);
		roots_[f] = make_node(key, nullptr);
	}
}

TerrainStreamer::~TerrainStreamer() {
	pool_.reset(); // espera a los hilos antes de destruir el resto
}

std::unique_ptr<TerrainStreamer::Node> TerrainStreamer::make_node(const ChunkKey &key, Node *parent) {
	auto n = std::make_unique<Node>();
	n->key = key;
	n->id = next_id_++;
	n->parent = parent;
	n->edge = chunk_edge_length(source_->radius(), key.depth);
	estimate_bounds(*n);
	by_id_[n->id] = n.get();
	return n;
}

void TerrainStreamer::estimate_bounds(Node &n) const {
	// Antes de tener malla: alturas macro en 3x3 puntos con un margen para el
	// detalle (alcanza para decidir el nivel de detalle).
	double s0, t0, size;
	chunk_rect(n.key, s0, t0, size);
	double hmin = 1e300, hmax = -1e300;
	for (int j = 0; j <= 2; ++j) {
		for (int i = 0; i <= 2; ++i) {
			const double h = source_->macro_height(CubeSphere::face_point(n.key.face, s0 + size * i * 0.5, t0 + size * j * 0.5));
			hmin = std::min(hmin, h);
			hmax = std::max(hmax, h);
		}
	}
	const double margin = 1.6 * source_->detail_amplitude(std::max(hmax, 0.0)) + 100.0 + TerrainSource::MAX_FOOTHILL;
	chunk_bounds(n.key, source_->radius(), hmin - margin, hmax + margin, n.bmin, n.bmax);
}

template <typename F>
void TerrainStreamer::for_each(Node &n, F &&f) {
	f(n);
	if (n.split) {
		for (auto &c : n.children) {
			for_each(*c, f);
		}
	}
}

void TerrainStreamer::set_visible(Node &n, bool v) {
	if (n.visible == v) {
		return;
	}
	n.visible = v;
	StreamEvent e;
	e.kind = v ? StreamEvent::SHOW : StreamEvent::HIDE;
	e.id = n.id;
	e.depth = n.key.depth;
	events_.push_back(std::move(e));
}

void TerrainStreamer::remove_children(Node &n) {
	if (!n.split) {
		return;
	}
	for (auto &c : n.children) {
		remove_children(*c);
		StreamEvent e;
		e.kind = StreamEvent::REMOVE;
		e.id = c->id;
		e.depth = c->key.depth;
		events_.push_back(std::move(e));
		by_id_.erase(c->id);
		c.reset();
	}
	n.split = false;
}

bool TerrainStreamer::behind_horizon(const Node &n, const Vec3 &camera) const {
	if (!settings_.horizon_culling) {
		return false;
	}
	// Esfera que tapa: por debajo de todo el terreno. La esfera del nodo está
	// oculta si cae entera dentro de la silueta de esa esfera vista desde la
	// cámara y más lejos que el horizonte.
	const double occluder = source_->radius() + source_->min_height();
	const double cam = camera.length();
	if (cam <= occluder) {
		return false;
	}
	const Vec3 center = (n.bmin + n.bmax) * 0.5;
	const double rb = 0.5 * (n.bmax - n.bmin).length();
	const Vec3 d = center - camera;
	const double dist = d.length();
	const double horizon = std::sqrt(cam * cam - occluder * occluder);
	if (dist - rb <= horizon) {
		return false;
	}
	const double beta = std::asin(occluder / cam);
	const double gamma = std::asin(std::min(1.0, rb / dist));
	const double alpha = std::acos(std::clamp(d.dot(-camera) / (dist * cam), -1.0, 1.0));
	return alpha + gamma < beta;
}

void TerrainStreamer::refine(Node &n, const Vec3 &camera) {
	n.distance = box_distance(camera, n.bmin, n.bmax);
	n.hidden = behind_horizon(n, camera);
	const double limit = settings_.split_factor * n.edge;
	const bool want_split = n.key.depth < settings_.max_depth && n.distance < limit;
	const bool want_merge = n.key.depth >= settings_.max_depth || n.distance > 1.25 * limit;
	if (!n.split && want_split) {
		for (int c = 0; c < 4; ++c) {
			ChunkKey k;
			k.face = n.key.face;
			k.depth = static_cast<uint8_t>(n.key.depth + 1);
			k.x = n.key.x * 2 + (c & 1);
			k.y = n.key.y * 2 + (c >> 1);
			n.children[c] = make_node(k, &n);
		}
		n.split = true;
	} else if (n.split && want_merge && n.ready()) {
		remove_children(n);
	}
	if (n.split) {
		for (auto &c : n.children) {
			refine(*c, camera);
		}
	}
}

bool TerrainStreamer::compute_coverable(Node &n) {
	bool children = n.split;
	if (n.split) {
		for (auto &c : n.children) {
			children = compute_coverable(*c) && children;
		}
	}
	// coverable: el nodo puede dibujarse entero (con su malla o la de sus
	// hijos), o no hace falta porque queda detrás del horizonte.
	n.coverable = n.hidden || n.ready() || children;
	return n.coverable;
}

void TerrainStreamer::assign_visibility(Node &n, bool parent_shown) {
	if (parent_shown || n.hidden) {
		set_visible(n, false);
		if (n.split) {
			for (auto &c : n.children) {
				assign_visibility(*c, true);
			}
		}
		return;
	}
	bool children_cover = n.split;
	if (n.split) {
		for (auto &c : n.children) {
			children_cover = children_cover && c->coverable;
		}
	}
	if (children_cover) {
		set_visible(n, false);
		for (auto &c : n.children) {
			assign_visibility(*c, false);
		}
	} else if (n.ready()) {
		set_visible(n, true);
		if (n.split) {
			for (auto &c : n.children) {
				assign_visibility(*c, true);
			}
		}
	} else {
		// Sin malla todavía (solo al arrancar): se muestra lo que haya debajo.
		set_visible(n, false);
		if (n.split) {
			for (auto &c : n.children) {
				assign_visibility(*c, false);
			}
		}
	}
}

void TerrainStreamer::collect(Node &n, std::vector<Node *> &out) {
	if (n.wanted > n.built && !n.in_flight) {
		out.push_back(&n);
	}
	if (n.split) {
		for (auto &c : n.children) {
			collect(*c, out);
		}
	}
}

void TerrainStreamer::dispatch(const Vec3 &camera) {
	(void)camera;
	const size_t slots =
			in_flight_ >= static_cast<size_t>(settings_.max_jobs_in_flight) ? 0 : settings_.max_jobs_in_flight - in_flight_;
	if (slots == 0) {
		return;
	}
	std::vector<Node *> wanted;
	for (auto &r : roots_) {
		collect(*r, wanted);
	}
	// Primero lo cercano; los nodos divididos (ocultos) después.
	auto priority = [this](const Node *n) {
		return n->distance + (n->split ? settings_.split_factor * n->edge : 0.0);
	};
	const size_t count = std::min(slots, wanted.size());
	std::partial_sort(wanted.begin(), wanted.begin() + count, wanted.end(),
			[&](const Node *a, const Node *b) { return priority(a) < priority(b); });
	for (size_t i = 0; i < count; ++i) {
		Node &n = *wanted[i];
		n.in_flight = true;
		++in_flight_;
		auto source = source_;
		auto edits = edits_;
		auto columns = n.columns;
		const ChunkKey key = n.key;
		const ChunkSettings chunk = settings_.chunk;
		const uint64_t id = n.id;
		const uint32_t version = n.wanted;
		pool_->submit(priority(&n), [this, source, edits, columns, key, chunk, id, version] {
			auto mesh = build_chunk(*source, *edits, key, chunk, columns);
			std::lock_guard<std::mutex> lock(results_mutex_);
			results_.push_back(Result{ id, version, std::move(mesh) });
		});
	}
}

void TerrainStreamer::update(const Vec3 &camera) {
	// 1) Resultados de los hilos.
	std::vector<Result> done;
	{
		std::lock_guard<std::mutex> lock(results_mutex_);
		done.swap(results_);
	}
	for (Result &r : done) {
		--in_flight_;
		auto it = by_id_.find(r.id);
		if (it == by_id_.end()) {
			continue; // el nodo se borró mientras se construía
		}
		Node &n = *it->second;
		n.in_flight = false;
		n.built = r.version;
		n.mesh = r.mesh;
		// Si la fuente cambió después de pedir esta malla, sus alturas no sirven.
		n.columns = r.version >= n.columns_from ? r.mesh->columns : nullptr;
		n.bmin = r.mesh->bounds_min;
		n.bmax = r.mesh->bounds_max;
		avg_build_ms_ = avg_build_ms_ == 0.0 ? r.mesh->build_ms : 0.95 * avg_build_ms_ + 0.05 * r.mesh->build_ms;
		StreamEvent e;
		e.kind = StreamEvent::MESH;
		e.id = n.id;
		e.depth = n.key.depth;
		e.mesh = r.mesh;
		events_.push_back(std::move(e));
	}

	// 2) Nivel de detalle.
	for (auto &r : roots_) {
		refine(*r, camera);
	}

	// 3) Visibilidad sin huecos.
	for (auto &r : roots_) {
		compute_coverable(*r);
		assign_visibility(*r, false);
	}

	// 4) Trabajos nuevos.
	dispatch(camera);
}

std::vector<StreamEvent> TerrainStreamer::take_events() {
	std::vector<StreamEvent> out;
	out.swap(events_);
	return out;
}

void TerrainStreamer::add_edit(const TerrainEdit &edit) {
	auto list = std::make_shared<EditList>(*edits_);
	list->push_back(edit);
	edits_ = list;
	const double R = source_->radius();
	for (auto &r : roots_) {
		for_each(*r, [&](Node &n) {
			// Misma prueba que usa build_chunk: si la edición entra en la malla
			// de un chunk, ese chunk se rearma (aunque su malla actual esté lejos,
			// por ejemplo en el fondo de un pozo o en la punta de una torre).
			if (edit_reaches_chunk(edit, n.key, R, settings_.chunk.cells)) {
				++n.wanted;
			}
		});
	}
}

void TerrainStreamer::set_edits(EditList edits) {
	edits_ = std::make_shared<EditList>(std::move(edits));
	for (auto &r : roots_) {
		for_each(*r, [&](Node &n) { ++n.wanted; });
	}
}

void TerrainStreamer::set_source(std::shared_ptr<const TerrainSource> source,
		const std::vector<std::pair<Vec3, double>> &regions) {
	source_ = std::move(source);
	for (auto &r : roots_) {
		for_each(*r, [&](Node &n) {
			for (const auto &[center, radius] : regions) {
				if (box_distance(center, n.bmin, n.bmax) <= radius) {
					++n.wanted;
					n.columns = nullptr;
					n.columns_from = n.wanted;
					break;
				}
			}
		});
	}
}

StreamerStats TerrainStreamer::stats() const {
	StreamerStats s;
	s.in_flight = in_flight_;
	s.last_build_ms = avg_build_ms_;
	for (const auto &r : roots_) {
		const_cast<TerrainStreamer *>(this)->for_each(*r, [&](Node &n) {
			++s.nodes;
			s.behind_horizon += n.hidden ? 1 : 0;
			if (n.wanted > n.built) {
				++s.queued;
			}
			if (n.visible) {
				++s.visible;
				s.deepest_visible = std::max(s.deepest_visible, static_cast<int>(n.key.depth));
				++s.visible_by_depth[n.key.depth];
				if (n.mesh) {
					s.triangles += (n.mesh->terrain.indices.size() + n.mesh->water.indices.size()) / 3;
				}
			}
		});
	}
	return s;
}

bool TerrainStreamer::is_detailed_at(const Vec3 &world) const {
	int depth = 0;
	return visible_node_at(world, &depth) != 0 && depth >= settings_.max_depth;
}

uint64_t TerrainStreamer::visible_node_at(const Vec3 &world, int *depth) const {
	int face;
	double s, t;
	CubeSphere::face_coords(world, face, s, t);
	const Node *n = roots_[face].get();
	while (n) {
		if (n->visible) {
			if (depth) {
				*depth = n->key.depth;
			}
			return n->id;
		}
		if (!n->split) {
			return 0;
		}
		double s0, t0, size;
		chunk_rect(n->key, s0, t0, size);
		const int cx = s >= s0 + 0.5 * size ? 1 : 0;
		const int cy = t >= t0 + 0.5 * size ? 1 : 0;
		n = n->children[cy * 2 + cx].get();
	}
	return 0;
}

bool TerrainStreamer::is_idle() const {
	if (in_flight_ > 0) {
		return false;
	}
	bool idle = true;
	for (const auto &r : roots_) {
		const_cast<TerrainStreamer *>(this)->for_each(*r, [&](Node &n) { idle = idle && n.wanted <= n.built; });
	}
	return idle;
}

} // namespace tp
