// Pruebas del núcleo sin framework externo. Se ejecutan con ctest.

#include "tp/climate.h"
#include "tp/cube_sphere.h"
#include "tp/drainage.h"
#include "tp/noise.h"
#include "tp/chunk_mesher.h"
#include "tp/terrain_field.h"
#include "tp/terrain_streamer.h"

#include <chrono>
#include <memory>
#include <thread>

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int failures = 0;

#define CHECK(cond)                                                          \
	do {                                                                     \
		if (!(cond)) {                                                       \
			std::printf("FALLO %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
			++failures;                                                      \
		}                                                                    \
	} while (0)

void test_grid() {
	const tp::CubeSphere grid(32, 6371000.0);
	const double pi = 3.14159265358979323846;
	double total = 0.0;
	double min_a = 1e300, max_a = 0.0;
	for (uint32_t c = 0; c < grid.cell_count(); ++c) {
		total += grid.area(c);
		min_a = std::min(min_a, grid.area(c));
		max_a = std::max(max_a, grid.area(c));
		CHECK(grid.locate(grid.center(c)) == c);
		const auto &nb = grid.neighbors(c);
		CHECK(nb.count >= 7); // 7 solo en las 8 esquinas del cubo
		for (uint8_t k = 0; k < nb.count; ++k) {
			// Vecindad simétrica.
			const auto &back = grid.neighbors(nb.cell[k]);
			bool found = false;
			for (uint8_t j = 0; j < back.count; ++j) {
				found |= back.cell[j] == c;
			}
			CHECK(found);
		}
	}
	const double expected = 4.0 * pi * 6371000.0 * 6371000.0;
	CHECK(std::abs(total - expected) / expected < 1e-9);
	// La deformación tangente mantiene las celdas parecidas en tamaño.
	CHECK(max_a / min_a < 1.5);
	std::printf("grilla: área total ok, relación de áreas max/min %.3f\n", max_a / min_a);
}

void test_noise_determinism() {
	const tp::GradientNoise3D a(42), b(42), c(43);
	const tp::Vec3 p(0.3, -1.2, 2.7);
	CHECK(a.fbm(p, 5) == b.fbm(p, 5));
	CHECK(a.fbm(p, 5) != c.fbm(p, 5));
}

void test_drainage() {
	const tp::CubeSphere grid(48, 6371000.0);
	tp::DrainageParams params;
	params.seed = 7;
	params.iterations = 60;
	tp::DrainageSimulator sim(grid, params);
	sim.generate();

	uint32_t land = 0;
	for (uint32_t c = 0; c < grid.cell_count(); ++c) {
		if (sim.is_ocean(c)) {
			CHECK(sim.receiver(c) == tp::DrainageSimulator::NO_CELL);
			continue;
		}
		++land;
		// Toda celda de tierra llega al océano bajando estrictamente
		// sobre la superficie rellenada (sin depresiones ni ciclos).
		uint32_t cur = c;
		int steps = 0;
		while (!sim.is_ocean(cur) && steps <= static_cast<int>(grid.cell_count())) {
			const uint32_t r = sim.receiver(cur);
			CHECK(r != tp::DrainageSimulator::NO_CELL);
			if (r == tp::DrainageSimulator::NO_CELL) {
				break;
			}
			const double hr = sim.is_ocean(r) ? 0.0 : sim.surface(r);
			CHECK(hr < sim.surface(cur));
			cur = r;
			++steps;
		}
		CHECK(sim.is_ocean(cur));
		CHECK(sim.discharge(c) > 0.0);
		CHECK(sim.basin(c) != tp::DrainageSimulator::NO_CELL);
	}
	const double ocean_frac = 1.0 - static_cast<double>(land) / grid.cell_count();
	CHECK(ocean_frac > 0.5 && ocean_frac < 0.7);
	CHECK(sim.max_height() > 200.0);

	// Conservación: el caudal que llega al mar es igual a la lluvia sobre la tierra.
	double rain = 0.0, outflow = 0.0;
	for (uint32_t c = 0; c < grid.cell_count(); ++c) {
		if (sim.is_ocean(c)) {
			continue;
		}
		rain += grid.area(c) / tp::DrainageSimulator::SECONDS_PER_YEAR;
		if (sim.is_ocean(sim.receiver(c))) {
			outflow += sim.discharge(c);
		}
	}
	CHECK(std::abs(rain - outflow) / rain < 1e-9);

	// Determinismo: misma semilla, mismo planeta.
	tp::DrainageSimulator again(grid, params);
	again.generate();
	CHECK(again.heights() == sim.heights());

	std::printf("drenaje: océano %.1f%%, altura máxima %.0f m\n", 100.0 * ocean_frac, sim.max_height());
}

void test_climate() {
	const tp::CubeSphere grid(48, 6371000.0);
	tp::DrainageParams params;
	params.seed = 5;
	params.iterations = 60;
	tp::DrainageSimulator sim(grid, params);
	sim.generate();
	tp::ClimateParams cp;
	cp.seed = params.seed;
	tp::ClimateSimulator climate(sim, cp);
	climate.generate();

	// Temperatura: baja con la latitud y con la altura (-6,5 °C/km).
	CHECK(std::abs(climate.base_temperature(0.0, 0.0) - cp.equator_temperature_c) < 1e-9);
	CHECK(std::abs(climate.base_temperature(1.5707963267948966, 0.0) - cp.pole_temperature_c) < 1e-9);
	CHECK(std::abs(climate.base_temperature(0.5, 0.0) - climate.base_temperature(0.5, 2000.0) - 13.0) < 1e-9);

	// Whittaker: casos claros.
	CHECK(tp::ClimateSimulator::classify(26.0, 3.0) == tp::Biome::TROPICAL_RAINFOREST);
	CHECK(tp::ClimateSimulator::classify(26.0, 0.1) == tp::Biome::HOT_DESERT);
	CHECK(tp::ClimateSimulator::classify(25.0, 1.0) == tp::Biome::SAVANNA);
	CHECK(tp::ClimateSimulator::classify(12.0, 1.2) == tp::Biome::TEMPERATE_FOREST);
	CHECK(tp::ClimateSimulator::classify(8.0, 0.5) == tp::Biome::TEMPERATE_GRASSLAND);
	CHECK(tp::ClimateSimulator::classify(0.0, 0.6) == tp::Biome::BOREAL_FOREST);
	CHECK(tp::ClimateSimulator::classify(-7.0, 0.3) == tp::Biome::TUNDRA);
	CHECK(tp::ClimateSimulator::classify(-20.0, 0.2) == tp::Biome::ICE_SHEET);

	const double pi = 3.14159265358979323846;
	double total_area = 0.0, rain = 0.0, runoff_land = 0.0, outflow = 0.0;
	double eq_t = 0.0, eq_n = 0.0, pole_t = 0.0, pole_n = 0.0;
	for (uint32_t c = 0; c < grid.cell_count(); ++c) {
		const double a = grid.area(c);
		total_area += a;
		rain += climate.precipitation(c) * a;
		CHECK(climate.precipitation(c) >= 0.0);
		CHECK(std::isfinite(climate.temperature(c)));
		CHECK(climate.wind(c).length() <= 1.0 + 1e-9);
		// El viento es tangente a la esfera.
		CHECK(std::abs(climate.wind(c).dot(grid.center(c))) < 1e-9);
		const double lat = std::asin(grid.center(c).y) * 180.0 / pi;
		if (sim.is_ocean(c)) {
			CHECK(climate.biome(c) == tp::Biome::OCEAN || climate.biome(c) == tp::Biome::SEA_ICE);
			if (std::abs(lat) < 10.0) {
				eq_t += climate.temperature(c);
				eq_n += 1.0;
			} else if (std::abs(lat) > 75.0) {
				pole_t += climate.temperature(c);
				pole_n += 1.0;
			}
			continue;
		}
		CHECK(climate.biome(c) != tp::Biome::OCEAN && climate.biome(c) != tp::Biome::SEA_ICE);
		CHECK(climate.evapotranspiration(c) >= 0.0);
		if (sim.lake_depth(c) <= 1.0) {
			// Fuera de los lagos la evapotranspiración no supera la lluvia.
			CHECK(climate.runoff(c) >= -1e-12);
			CHECK(climate.evapotranspiration(c) <= climate.precipitation(c) + 1e-12);
		}
		runoff_land += std::max(0.0, climate.runoff(c)) * a / tp::DrainageSimulator::SECONDS_PER_YEAR;
	}
	CHECK(eq_n > 0 && pole_n > 0 && eq_t / eq_n > pole_t / pole_n + 30.0);
	// La precipitación se escala a la media pedida.
	CHECK(std::abs(rain / total_area - cp.mean_precipitation_m_per_yr) < 1e-6);

	// Los caudales pasan a usar la escorrentía: lo que llega al mar no supera
	// la escorrentía positiva (los lagos áridos pueden perder agua).
	climate.apply_to_drainage(sim);
	for (uint32_t c = 0; c < grid.cell_count(); ++c) {
		if (!sim.is_ocean(c)) {
			CHECK(sim.discharge(c) >= 0.0);
			if (sim.is_ocean(sim.receiver(c))) {
				outflow += sim.discharge(c);
			}
		}
	}
	CHECK(outflow <= runoff_land * (1.0 + 1e-9));
	CHECK(outflow > 0.0);

	// Determinismo.
	tp::ClimateSimulator again(sim, cp);
	again.generate();
	CHECK(again.precipitations() == climate.precipitations());

	std::printf("clima: ecuador %.1f °C, polos %.1f °C, caudal al mar %.0f m3/s\n", eq_t / eq_n, pole_t / pole_n,
			outflow);
}


// Planeta chico compartido por las pruebas del paso 3.
struct World {
	std::shared_ptr<tp::CubeSphere> grid;
	std::unique_ptr<tp::DrainageSimulator> sim;
	std::unique_ptr<tp::ClimateSimulator> climate;
	std::shared_ptr<tp::TerrainSource> source;
};

World &world() {
	static World w = [] {
		World x;
		x.grid = std::make_shared<tp::CubeSphere>(64, 6371000.0);
		tp::DrainageParams params;
		params.seed = 3;
		params.iterations = 60;
		x.sim = std::make_unique<tp::DrainageSimulator>(*x.grid, params);
		x.sim->generate();
		tp::ClimateParams cp;
		cp.seed = 3;
		x.climate = std::make_unique<tp::ClimateSimulator>(*x.sim, cp);
		x.climate->generate();
		x.climate->apply_to_drainage(*x.sim);
		tp::TerrainParams tparams;
		tparams.seed = 3;
		x.source = std::make_shared<tp::TerrainSource>(x.grid, *x.sim, x.climate.get(), tparams);
		return x;
	}();
	return w;
}

// Clave del chunk de profundidad depth que contiene una dirección.
tp::ChunkKey key_at(const tp::Vec3 &dir, int depth) {
	int face;
	double s, t;
	tp::CubeSphere::face_coords(dir, face, s, t);
	tp::ChunkKey k;
	k.face = static_cast<uint8_t>(face);
	k.depth = static_cast<uint8_t>(depth);
	const double n = static_cast<double>(1u << depth);
	k.x = static_cast<uint32_t>(std::min(n - 1, std::floor((s + 1.0) * 0.5 * n)));
	k.y = static_cast<uint32_t>(std::min(n - 1, std::floor((t + 1.0) * 0.5 * n)));
	return k;
}

void test_macro_continuity() {
	const tp::TerrainSource &src = *world().source;
	tp::Pcg32 rng(11);
	double worst = 0.0;
	for (int i = 0; i < 20000; ++i) {
		tp::Vec3 p(rng.next_double() * 2 - 1, rng.next_double() * 2 - 1, rng.next_double() * 2 - 1);
		if (i % 2 == 0) {
			// La mitad cerca de una arista del cubo, donde cambian las caras.
			p.x = (p.x >= 0 ? 1.0 : -1.0) * std::max(std::abs(p.x), std::abs(p.y));
			p.y = (p.y >= 0 ? 1.0 : -1.0) * std::abs(p.x) * (1.0 - 1e-7 * rng.next_double());
		}
		const tp::Vec3 a = p.normalized();
		const tp::Vec3 b = (a + tp::Vec3(1e-7, -1e-7, 1e-7)).normalized(); // ~1 m
		worst = std::max(worst, std::abs(src.macro_height(a) - src.macro_height(b)));
	}
	// Con 1 m de paso y pendientes macro de pocos %, un salto se notaría.
	CHECK(worst < 0.5);
	std::printf("relieve macro: salto máximo en 1 m = %.4f m\n", worst);
}

void test_column_determinism() {
	const tp::TerrainSource &src = *world().source;
	const tp::Vec3 dir = src.find_spawn_direction();
	std::vector<tp::RiverSegment> small, big;
	src.gather_rivers(dir, 50.0, 1.2, small);
	src.gather_rivers((dir + tp::Vec3(0.001, 0, 0)).normalized(), 20000.0, 1.2, big);
	CHECK(!small.empty());
	tp::Pcg32 rng(5);
	for (int i = 0; i < 200; ++i) {
		const tp::Vec3 d = (dir + tp::Vec3(rng.next_double() - 0.5, rng.next_double() - 0.5, rng.next_double() - 0.5) * 1e-5).normalized();
		CHECK(src.column(d, 1.2, small).height == src.column(d, 1.2, big).height);
	}
	// En el centro de la celda de partida pasa el río: hay cauce.
	CHECK(src.column(dir, 1.2, small).wet > 0.5f);
	CHECK(src.touches_river(dir * (src.radius() + src.column(dir, 1.2, small).height), 3.0));
}

std::vector<tp::Vec3> boundary_points(const tp::ChunkMesh &m, double s_lo, double s_hi) {
	std::vector<tp::Vec3> out;
	for (size_t i = 0; i < m.terrain.vertex_count(); ++i) {
		const tp::Vec3 p = tp::Vec3(m.terrain.positions[i * 3], m.terrain.positions[i * 3 + 1], m.terrain.positions[i * 3 + 2]) + m.origin;
		int face;
		double s, t;
		tp::CubeSphere::face_coords(p, face, s, t);
		if (face == m.key.face && s >= s_lo && s <= s_hi) {
			out.push_back(p);
		}
	}
	return out;
}

void test_chunks() {
	const tp::TerrainSource &src = *world().source;
	const tp::Vec3 dir = src.find_spawn_direction();
	tp::ChunkSettings cs;
	const int depth = 15;
	tp::ChunkKey a = key_at(dir, depth);
	a.x &= ~1u; // que b quede a la derecha dentro de la misma cara
	tp::ChunkKey b = a;
	b.x += 1;
	const tp::EditList none;
	auto t0 = std::chrono::steady_clock::now();
	auto ma = tp::build_chunk(src, none, a, cs);
	auto mb = tp::build_chunk(src, none, b, cs);
	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 2;
	CHECK(!ma->terrain.empty() && !mb->terrain.empty());

	// Sin rendijas: los vértices de la franja compartida (última celda de a,
	// primera celda de relleno de b) son los mismos en los dos chunks.
	double s0, t0r, size;
	tp::chunk_rect(a, s0, t0r, size);
	const double ds = size / cs.cells;
	const double edge = s0 + size;
	const auto pa = boundary_points(*ma, edge - ds * 1.0001, edge);
	const auto pb = boundary_points(*mb, edge - ds * 1.0001, edge);
	CHECK(!pa.empty() && !pb.empty());
	// Los cuadriláteros de b en el borde usan vértices de la celda de relleno:
	// todos tienen que existir en a en el mismo lugar. (a puede tener alguno
	// más, usado solo por sus propios cuadriláteros internos.)
	size_t matched = 0;
	for (const tp::Vec3 &q : pb) {
		for (const tp::Vec3 &p : pa) {
			if ((p - q).length() < 0.01) {
				++matched;
				break;
			}
		}
	}
	CHECK(matched == pb.size());

	// Normales hacia afuera y triángulos en sentido horario vistos desde afuera.
	size_t outward = 0, cw = 0, tris = 0;
	const tp::MeshBuffers &m = ma->terrain;
	for (size_t i = 0; i < m.vertex_count(); ++i) {
		const tp::Vec3 p = tp::Vec3(m.positions[i * 3], m.positions[i * 3 + 1], m.positions[i * 3 + 2]) + ma->origin;
		const tp::Vec3 n(m.normals[i * 3], m.normals[i * 3 + 1], m.normals[i * 3 + 2]);
		outward += n.dot(p.normalized()) > 0.0 ? 1 : 0;
	}
	for (size_t t = 0; t + 2 < m.indices.size(); t += 3) {
		auto P = [&](uint32_t i) { return tp::Vec3(m.positions[i * 3], m.positions[i * 3 + 1], m.positions[i * 3 + 2]); };
		const tp::Vec3 A = P(m.indices[t]), B = P(m.indices[t + 1]), Cc = P(m.indices[t + 2]);
		const tp::Vec3 g = (B - A).cross(Cc - A);
		if (g.length() < 1e-9) {
			continue;
		}
		++tris;
		cw += g.dot((A + ma->origin).normalized()) < 0.0 ? 1 : 0;
	}
	// Los faldones son de doble cara: la mitad de sus triángulos quedan al revés.
	CHECK(outward > m.vertex_count() * 9 / 10);
	CHECK(cw > tris * 3 / 4);

	// Excavar en el centro del chunk baja la superficie ahí.
	std::vector<tp::RiverSegment> rivers;
	const double fine = tp::chunk_voxel_size(src.radius(), 17, cs.cells);
	src.gather_rivers(dir, 100.0, fine, rivers);
	const tp::Vec3 surface = dir * (src.radius() + src.column(dir, fine, rivers).height);
	tp::EditList edits = { tp::TerrainEdit{ surface, 6.0, false } };
	tp::ChunkKey kc = key_at(dir, 17); // vóxel de ~2,4 m
	auto before = tp::build_chunk(src, none, kc, cs);
	auto after = tp::build_chunk(src, edits, kc, cs, before->columns);
	auto lowest_near = [&](const tp::ChunkMesh &mm) {
		double low = 1e300;
		for (size_t i = 0; i < mm.terrain.vertex_count(); ++i) {
			const tp::Vec3 p = tp::Vec3(mm.terrain.positions[i * 3], mm.terrain.positions[i * 3 + 1], mm.terrain.positions[i * 3 + 2]) + mm.origin;
			if ((p - surface).length() < 8.0) {
				low = std::min(low, p.length());
			}
		}
		return low;
	};
	CHECK(lowest_near(*after) < lowest_near(*before) - 3.0);

	// El rayo desde arriba choca con el terreno excavado.
	const tp::RayHit hit = tp::raycast_terrain(src, edits, surface + dir * 30.0, -dir, 100.0, fine);
	CHECK(hit.hit && hit.distance > 33.0 && hit.distance < 38.0);
	CHECK(hit.normal.dot(dir) > 0.5);

	std::printf("chunks: %zu y %zu vértices, %d capas, %.1f ms por chunk, %zu/%zu vértices de borde iguales\n",
			ma->terrain.vertex_count(), mb->terrain.vertex_count(), ma->layers, ms, matched, pb.size());
}

void test_local_drainage() {
	const World &w = world();
	// Represa: se levanta una celda de río y se compara el recálculo local con el global.
	uint32_t dam = tp::DrainageSimulator::NO_CELL;
	for (uint32_t c = 0; c < w.grid->cell_count(); ++c) {
		if (!w.sim->is_ocean(c) && w.sim->discharge(c) > 2000.0 && w.sim->surface(c) < 400.0) {
			dam = c;
			break;
		}
	}
	CHECK(dam != tp::DrainageSimulator::NO_CELL);
	if (dam == tp::DrainageSimulator::NO_CELL) {
		return;
	}
	tp::DrainageSimulator local = *w.sim;
	tp::DrainageSimulator global = *w.sim;
	local.adjust_height(dam, 800.0);
	global.adjust_height(dam, 800.0);
	const auto t0 = std::chrono::steady_clock::now();
	const auto change = local.recompute_flow_local({ dam });
	const double local_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	const auto t1 = std::chrono::steady_clock::now();
	global.recompute_flow();
	const double global_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
	CHECK(!change.receiver_changed.empty());
	size_t differ = 0;
	for (uint32_t c = 0; c < w.grid->cell_count(); ++c) {
		if (local.receiver(c) != global.receiver(c) ||
				std::abs(local.discharge(c) - global.discharge(c)) > 1e-6 * (1.0 + global.discharge(c))) {
			++differ;
		}
	}
	CHECK(differ == 0);
	std::printf("drenaje local: %zu celdas en la región, %zu receptores cambiados, %.1f ms (global %.1f ms)\n",
			change.region.size(), change.receiver_changed.size(), local_ms, global_ms);
}

void test_streamer() {
	const World &w = world();
	tp::StreamerSettings ss;
	ss.max_depth = 16;
	tp::TerrainStreamer streamer(w.source, ss);
	const tp::Vec3 dir = w.source->find_spawn_direction();
	std::vector<tp::RiverSegment> rivers;
	w.source->gather_rivers(dir, 100.0, 0.0, rivers);
	const double ground = w.source->radius() + w.source->column(dir, 0.0, rivers).height;
	const tp::Vec3 camera = dir * (ground + 40.0);
	const auto t0 = std::chrono::steady_clock::now();
	size_t meshes = 0;
	for (int frame = 0; frame < 20000; ++frame) {
		streamer.update(camera);
		for (const auto &e : streamer.take_events()) {
			meshes += e.kind == tp::StreamEvent::MESH ? 1 : 0;
		}
		if (streamer.is_idle() && frame > 2) {
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	const double load_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	const tp::StreamerStats st = streamer.stats();
	for (int d = 0; d <= ss.max_depth; ++d) {
		std::printf("%d:%d ", d, st.visible_by_depth[d]);
	}
	std::printf("\n");
	CHECK(streamer.is_idle());
	CHECK(st.deepest_visible == ss.max_depth);
	CHECK(streamer.is_detailed_at(camera));
	CHECK(st.visible > 20);

	// Una edición rearma solo unos pocos chunks.
	streamer.add_edit(tp::TerrainEdit{ dir * ground, 5.0, false });
	size_t rebuilt = 0;
	for (int frame = 0; frame < 5000; ++frame) {
		streamer.update(camera);
		for (const auto &e : streamer.take_events()) {
			rebuilt += e.kind == tp::StreamEvent::MESH ? 1 : 0;
		}
		if (streamer.is_idle()) {
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	CHECK(rebuilt > 0 && rebuilt < 20);
	std::printf("streamer: %zu nodos, %zu visibles, %zu triángulos, %zu mallas en %.0f ms (%.1f ms/chunk), "
				"la edición rearmó %zu\n",
			st.nodes, st.visible, st.triangles, meshes, load_ms, st.last_build_ms, rebuilt);
}

} // namespace

// Ediciones apiladas (un pozo hondo y una torre) a caballo del borde entre dos
// chunks: las dos mallas tienen que llegar al fondo y a la cima, y coincidir
// en el borde.
void test_deep_edits() {
	const tp::TerrainSource &src = *world().source;
	const tp::Vec3 dir = src.find_spawn_direction();
	tp::ChunkSettings cs;
	const int depth = 17;
	tp::ChunkKey a = key_at(dir, depth);
	a.x &= ~1u;
	tp::ChunkKey b = a;
	b.x += 1;
	double s0, t0, size;
	tp::chunk_rect(a, s0, t0, size);
	const double ds = size / cs.cells;
	const double edge = s0 + size;
	const double voxel = tp::chunk_voxel_size(src.radius(), depth, cs.cells);
	// Punto del borde, en el medio del lado.
	const tp::Vec3 on_edge = tp::CubeSphere::face_point(a.face, edge, t0 + 0.5 * size);
	std::vector<tp::RiverSegment> rivers;
	src.gather_rivers(on_edge, 200.0, voxel, rivers);
	const double ground = src.column(on_edge, voxel, rivers).height;
	const double r = 4.0;
	for (int mode = 0; mode < 2; ++mode) {
		const bool add = mode == 1;
		tp::EditList edits;
		const int steps = 12;
		for (int i = 0; i < steps; ++i) {
			const double h = ground + (add ? 1.0 : -1.0) * i * r;
			edits.push_back(tp::TerrainEdit{ on_edge * (src.radius() + h), r, add });
		}
		const double target = ground + (add ? 1.0 : -1.0) * ((steps - 1) * r + r);
		auto ma = tp::build_chunk(src, edits, a, cs);
		auto mb = tp::build_chunk(src, edits, b, cs);
		// Tiene que haber superficie en el fondo del pozo (o en la cima de la
		// torre), en las dos mallas. (No se mira el vértice más extremo: los
		// faldones del borde bajan unos vóxeles más.)
		const tp::Vec3 tip = on_edge * (src.radius() + target);
		for (const auto *m : { ma.get(), mb.get() }) {
			double nearest = 1e300;
			for (size_t i = 0; i < m->terrain.vertex_count(); ++i) {
				const tp::Vec3 p = tp::Vec3(m->terrain.positions[i * 3], m->terrain.positions[i * 3 + 1], m->terrain.positions[i * 3 + 2]) + m->origin;
				nearest = std::min(nearest, (p - tip).length());
			}
			std::printf("ediciones apiladas (%s, %.0f m): superficie a %.2f m del extremo\n", add ? "torre" : "pozo",
					(add ? 1.0 : -1.0) * (target - ground), nearest);
			CHECK(nearest < 1.5 * voxel);
		}
		const auto pa = boundary_points(*ma, edge - ds * 1.0001, edge);
		const auto pb = boundary_points(*mb, edge - ds * 1.0001, edge);
		size_t matched = 0;
		for (const tp::Vec3 &q : pb) {
			for (const tp::Vec3 &p : pa) {
				if ((p - q).length() < 0.01) {
					++matched;
					break;
				}
			}
		}
		CHECK(!pb.empty() && matched == pb.size());
	}
}

int main() {
	test_grid();
	test_noise_determinism();
	test_drainage();
	test_climate();
	test_macro_continuity();
	test_column_determinism();
	test_chunks();
	test_deep_edits();
	test_local_drainage();
	test_streamer();
	if (failures) {
		std::printf("%d fallos\n", failures);
		return 1;
	}
	std::printf("Todas las pruebas pasaron\n");
	return 0;
}
