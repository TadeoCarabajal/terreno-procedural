#include "tp/chunk_mesher.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <unordered_map>

namespace tp {

namespace {

constexpr double PI = 3.14159265358979323846;

inline double smoothstep(double e0, double e1, double x) {
	const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
	return t * t * (3.0 - 2.0 * t);
}

inline void grow(Vec3 &bmin, Vec3 &bmax, const Vec3 &p) {
	bmin = Vec3(std::min(bmin.x, p.x), std::min(bmin.y, p.y), std::min(bmin.z, p.z));
	bmax = Vec3(std::max(bmax.x, p.x), std::max(bmax.y, p.y), std::max(bmax.z, p.z));
}

struct Vertex {
	Vec3 world; // relativa al origen del chunk
	Vec3 up; // dirección radial
	Vec3 normal;
	int ci, cj; // celda (coordenadas de grilla) para detectar los bordes
	double gx, gy; // coordenadas de grilla continuas (para interpolar columnas)
	double altitude;
	int out = -1; // índice en la malla de salida
};

struct Quad {
	int v[4]; // c00, c10, c11, c01
	bool solid_low; // la densidad es negativa en el extremo bajo de la arista
	bool owned;
};

// Color de un vértice: bioma de las columnas, roca en pendientes fuertes,
// lecho húmedo en los cauces y arena bajo el agua.
void vertex_color(const ColumnData &cols, const Vertex &v, float *rgba) {
	const int S = cols.size;
	const double x = std::clamp(v.gx + 1.0, 0.0, S - 1.0001);
	const double y = std::clamp(v.gy + 1.0, 0.0, S - 1.0001);
	const int i = static_cast<int>(x), j = static_cast<int>(y);
	const double fx = x - i, fy = y - j;
	auto at = [&](int a, int b) -> const ColumnSample & { return cols.samples[static_cast<size_t>(b) * S + a]; };
	const ColumnSample &c00 = at(i, j), &c10 = at(i + 1, j), &c01 = at(i, j + 1), &c11 = at(i + 1, j + 1);
	auto bil = [&](float ColumnSample::*m) {
		return (c00.*m * (1 - fx) + c10.*m * fx) * (1 - fy) + (c01.*m * (1 - fx) + c11.*m * fx) * fy;
	};
	double r = bil(&ColumnSample::r), g = bil(&ColumnSample::g), b = bil(&ColumnSample::b);
	const double wet = bil(&ColumnSample::wet);

	const double slope = v.normal.dot(v.up);
	const double rock = smoothstep(0.80, 0.60, slope);
	r += (0.45 - r) * rock;
	g += (0.43 - g) * rock;
	b += (0.40 - b) * rock;
	const double under = smoothstep(0.5, -6.0, v.altitude) * (1.0 - rock);
	r += (0.58 - r) * under;
	g += (0.53 - g) * under;
	b += (0.40 - b) * under;
	const double w = 0.85 * wet;
	r += (0.27 - r) * w;
	g += (0.23 - g) * w;
	b += (0.17 - b) * w;
	rgba[0] = static_cast<float>(r);
	rgba[1] = static_cast<float>(g);
	rgba[2] = static_cast<float>(b);
	rgba[3] = 1.0f;
}

void push_vertex(MeshBuffers &m, const Vec3 &p, const Vec3 &n, const float *rgba) {
	m.positions.insert(m.positions.end(), { static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z) });
	m.normals.insert(m.normals.end(), { static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z) });
	m.colors.insert(m.colors.end(), { rgba[0], rgba[1], rgba[2], rgba[3] });
}

Vec3 vertex_at(const MeshBuffers &m, uint32_t i) {
	return Vec3(m.positions[i * 3], m.positions[i * 3 + 1], m.positions[i * 3 + 2]);
}

// Faldón de doble cara que baja desde la arista (a, b) a lo largo de -up.
void add_skirt(MeshBuffers &m, uint32_t a, uint32_t b, const Vec3 &up_a, const Vec3 &up_b, double depth) {
	const Vec3 pa = vertex_at(m, a), pb = vertex_at(m, b);
	const float *na = &m.normals[a * 3];
	const float *nb = &m.normals[b * 3];
	const Vec3 nva(na[0], na[1], na[2]), nvb(nb[0], nb[1], nb[2]);
	float ca[4], cb[4];
	std::copy(m.colors.begin() + a * 4, m.colors.begin() + a * 4 + 4, ca);
	std::copy(m.colors.begin() + b * 4, m.colors.begin() + b * 4 + 4, cb);
	const uint32_t a2 = static_cast<uint32_t>(m.vertex_count());
	push_vertex(m, pa - up_a * depth, nva, ca);
	const uint32_t b2 = a2 + 1;
	push_vertex(m, pb - up_b * depth, nvb, cb);
	m.indices.insert(m.indices.end(), { a, b, b2, a, b2, a2, a, b2, b, a, a2, b2 });
}

} // namespace

double chunk_edge_length(double radius, int depth) {
	return 0.5 * PI * radius / static_cast<double>(1ULL << depth);
}

double chunk_voxel_size(double radius, int depth, int cells) {
	return chunk_edge_length(radius, depth) / cells;
}

void chunk_rect(const ChunkKey &key, double &s0, double &t0, double &size) {
	size = 2.0 / static_cast<double>(1ULL << key.depth);
	s0 = -1.0 + key.x * size;
	t0 = -1.0 + key.y * size;
}

void chunk_bounds(const ChunkKey &key, double radius, double hmin, double hmax, Vec3 &bmin, Vec3 &bmax) {
	double s0, t0, size;
	chunk_rect(key, s0, t0, size);
	constexpr double BIG = 1e300;
	bmin = Vec3(BIG, BIG, BIG);
	bmax = Vec3(-BIG, -BIG, -BIG);
	constexpr int K = 4;
	for (int j = 0; j <= K; ++j) {
		for (int i = 0; i <= K; ++i) {
			const Vec3 d = CubeSphere::face_point(key.face, s0 + size * i / K, t0 + size * j / K);
			grow(bmin, bmax, d * (radius + hmin));
			grow(bmin, bmax, d * (radius + hmax));
		}
	}
	// La esfera se abomba entre los puntos muestreados.
	const double spacing = chunk_edge_length(radius, key.depth) / K;
	const double sag = spacing * spacing / (8.0 * radius) + 1.0;
	bmin = bmin - Vec3(sag, sag, sag);
	bmax = bmax + Vec3(sag, sag, sag);
}

bool edit_reaches_chunk(const TerrainEdit &edit, const ChunkKey &key, double radius, int cells) {
	const int N = std::max(4, cells);
	const double voxel = chunk_voxel_size(radius, key.depth, N);
	if (edit.radius < 0.5 * voxel) {
		return false; // más chica que medio vóxel: no se vería a este nivel
	}
	const double rc = edit.center.length();
	if (rc <= 0.0) {
		return false;
	}
	double s0, t0, size;
	chunk_rect(key, s0, t0, size);
	const double ds = size / N;
	// Cono que contiene la columna del chunk con la celda de relleno: eje en
	// el centro y abertura hasta la esquina más lejana.
	const Vec3 axis = CubeSphere::face_point(key.face, s0 + 0.5 * size, t0 + 0.5 * size);
	double cos_open = 1.0;
	for (int c = 0; c < 4; ++c) {
		const double s = (c & 1) ? s0 + size + ds : s0 - ds;
		const double t = (c & 2) ? t0 + size + ds : t0 - ds;
		cos_open = std::min(cos_open, CubeSphere::face_point(key.face, s, t).dot(axis));
	}
	const double open = std::acos(std::clamp(cos_open, -1.0, 1.0));
	const double angle = std::acos(std::clamp((edit.center / rc).dot(axis), -1.0, 1.0));
	const double outside = angle - open;
	if (outside <= 0.0) {
		return true;
	}
	if (outside >= 0.5 * PI) {
		return false;
	}
	// Distancia del centro de la edición al borde del cono. La suavización
	// (k = 0,2 r) y un par de vóxeles de margen cubren la mezcla con el terreno.
	return rc * std::sin(outside) <= 1.2 * edit.radius + 2.0 * voxel;
}

std::vector<uint32_t> edits_for_chunk(const EditList &edits, const ChunkKey &key, double radius, int cells) {
	std::vector<uint32_t> out;
	for (uint32_t i = 0; i < edits.size(); ++i) {
		if (edit_reaches_chunk(edits[i], key, radius, cells)) {
			out.push_back(i);
		}
	}
	return out;
}

std::shared_ptr<ChunkMesh> build_chunk(const TerrainSource &source, const EditList &edits, const ChunkKey &key,
		const ChunkSettings &settings, std::shared_ptr<const ColumnData> columns) {
	const auto clock0 = std::chrono::steady_clock::now();
	auto mesh = std::make_shared<ChunkMesh>();
	mesh->key = key;

	const int N = std::max(4, settings.cells);
	const int S = N + 3; // muestras por eje: grilla -1 .. N+1
	const int C = S - 1; // celdas por eje: grilla -1 .. N
	const double R = source.radius();
	double s0, t0, size;
	chunk_rect(key, s0, t0, size);
	const double ds = size / N;
	const double voxel = chunk_voxel_size(R, key.depth, N);
	mesh->voxel = voxel;
	const Vec3 center_dir = CubeSphere::face_point(key.face, s0 + 0.5 * size, t0 + 0.5 * size);
	mesh->origin = center_dir * R;
	const Vec3 origin = mesh->origin;

	// 1) Alturas de las columnas.
	if (!columns || columns->size != S) {
		auto cd = std::make_shared<ColumnData>();
		cd->size = S;
		cd->directions.resize(static_cast<size_t>(S) * S);
		cd->samples.resize(static_cast<size_t>(S) * S);
		double reach = 0.0;
		for (int j = 0; j < S; ++j) {
			for (int i = 0; i < S; ++i) {
				const Vec3 d = CubeSphere::face_point(key.face, s0 + (i - 1) * ds, t0 + (j - 1) * ds);
				cd->directions[static_cast<size_t>(j) * S + i] = d;
				reach = std::max(reach, (d - center_dir).length() * R);
			}
		}
		std::vector<RiverSegment> rivers;
		source.gather_rivers(center_dir, reach + voxel, voxel, rivers);
		cd->min_height = 1e300;
		cd->max_height = -1e300;
		for (size_t k = 0; k < cd->samples.size(); ++k) {
			cd->samples[k] = source.column(cd->directions[k], voxel, rivers);
			cd->min_height = std::min(cd->min_height, cd->samples[k].height);
			cd->max_height = std::max(cd->max_height, cd->samples[k].height);
		}
		columns = cd;
	}
	mesh->columns = columns;
	const ColumnData &cols = *columns;

	// 2) Ediciones que alcanzan la columna del chunk (a cualquier altura) y
	//    rango radial a mallar, que se estira para incluirlas enteras.
	Vec3 bmin, bmax;
	chunk_bounds(key, R, cols.min_height, cols.max_height, bmin, bmax);
	const std::vector<uint32_t> which = edits_for_chunk(edits, key, R, N);
	double rlo = R + cols.min_height - 2.0 * voxel;
	double rhi = R + cols.max_height + 2.0 * voxel;
	for (const uint32_t i : which) {
		const double rc = edits[i].center.length();
		rlo = std::min(rlo, rc - 1.2 * edits[i].radius - 2.0 * voxel);
		rhi = std::max(rhi, rc + 1.2 * edits[i].radius + 2.0 * voxel);
	}
	const double layer_h = N * voxel;
	int kmin = static_cast<int>(std::floor((rlo - R) / layer_h));
	int kmax = static_cast<int>(std::floor((rhi - R) / layer_h));
	kmax = std::min(kmax, kmin + settings.max_layers - 1);

	const double skirt = settings.skirt_voxels * voxel;
	std::vector<float> density(static_cast<size_t>(S) * S * S);
	std::vector<int> cell_vertex(static_cast<size_t>(C) * C * C);
	std::vector<Vertex> verts;
	std::vector<Quad> quads;
	auto D = [&](int i, int j, int k) -> float { return density[(static_cast<size_t>(k) * S + j) * S + i]; };

	MeshBuffers &out = mesh->terrain;
	for (int layer = kmin; layer <= kmax; ++layer) {
		const double r0 = R + layer * layer_h;
		// 3) Densidad en la grilla de la capa.
		bool any_neg = false, any_pos = false;
		for (int k = 0; k < S; ++k) {
			const double r = r0 + (k - 1) * voxel;
			for (int j = 0; j < S; ++j) {
				for (int i = 0; i < S; ++i) {
					const size_t col = static_cast<size_t>(j) * S + i;
					double d = r - (R + cols.samples[col].height);
					if (!which.empty()) {
						d = apply_edits(d, cols.directions[col] * r, edits, which);
					}
					const float f = static_cast<float>(d);
					density[(static_cast<size_t>(k) * S + j) * S + i] = f;
					any_neg |= f < 0.0f;
					any_pos |= f >= 0.0f;
				}
			}
		}
		if (!any_neg || !any_pos) {
			continue;
		}
		++mesh->layers;

		// 4) Un vértice por celda con cambio de signo.
		verts.clear();
		quads.clear();
		std::fill(cell_vertex.begin(), cell_vertex.end(), -1);
		static constexpr int CORNER[8][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 1, 1, 0 }, { 0, 0, 1 },
			{ 1, 0, 1 }, { 0, 1, 1 }, { 1, 1, 1 } };
		static constexpr int EDGE[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 },
			{ 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
		for (int ck = 0; ck < C; ++ck) {
			for (int cj = 0; cj < C; ++cj) {
				for (int ci = 0; ci < C; ++ci) {
					float v[8];
					int mask = 0;
					for (int c = 0; c < 8; ++c) {
						v[c] = D(ci + CORNER[c][0], cj + CORNER[c][1], ck + CORNER[c][2]);
						mask |= (v[c] < 0.0f ? 1 : 0) << c;
					}
					if (mask == 0 || mask == 255) {
						continue;
					}
					double sx = 0, sy = 0, sz = 0;
					int count = 0;
					for (const auto &e : EDGE) {
						const float a = v[e[0]], b = v[e[1]];
						if ((a < 0.0f) == (b < 0.0f)) {
							continue;
						}
						const double t = a / static_cast<double>(a - b);
						sx += CORNER[e[0]][0] + t * (CORNER[e[1]][0] - CORNER[e[0]][0]);
						sy += CORNER[e[0]][1] + t * (CORNER[e[1]][1] - CORNER[e[0]][1]);
						sz += CORNER[e[0]][2] + t * (CORNER[e[1]][2] - CORNER[e[0]][2]);
						++count;
					}
					Vertex vx;
					vx.gx = ci + sx / count - 1.0;
					vx.gy = cj + sy / count - 1.0;
					const double gz = ck + sz / count - 1.0;
					vx.ci = ci - 1;
					vx.cj = cj - 1;
					const Vec3 dir = CubeSphere::face_point(key.face, s0 + vx.gx * ds, t0 + vx.gy * ds);
					const double r = r0 + gz * voxel;
					vx.world = dir * r - origin;
					vx.up = dir;
					vx.altitude = r - R;
					cell_vertex[(static_cast<size_t>(ck) * C + cj) * C + ci] = static_cast<int>(verts.size());
					verts.push_back(vx);
				}
			}
		}

		// 5) Un cuadrilátero por arista que cruza la superficie. Las aristas con
		//    coordenadas de grilla en [0, N-1] son de este chunk; el resto
		//    (relleno) solo aporta a las normales.
		auto cellv = [&](int i, int j, int k) { return cell_vertex[(static_cast<size_t>(k) * C + j) * C + i]; };
		for (int k = 0; k < S; ++k) {
			for (int j = 0; j < S; ++j) {
				for (int i = 0; i < S; ++i) {
					const float d0 = D(i, j, k);
					const bool owned_base = i >= 1 && i <= N && j >= 1 && j <= N && k >= 1 && k <= N;
					for (int axis = 0; axis < 3; ++axis) {
						int i1 = i, j1 = j, k1 = k;
						(axis == 0 ? i1 : axis == 1 ? j1 : k1) += 1;
						if (i1 >= S || j1 >= S || k1 >= S) {
							continue;
						}
						const float d1 = D(i1, j1, k1);
						if ((d0 < 0.0f) == (d1 < 0.0f)) {
							continue;
						}
						int c[4];
						if (axis == 0) {
							if (j < 1 || k < 1 || i > C - 1 || j > C - 1 || k > C - 1) {
								continue;
							}
							c[0] = cellv(i, j - 1, k - 1);
							c[1] = cellv(i, j, k - 1);
							c[2] = cellv(i, j, k);
							c[3] = cellv(i, j - 1, k);
						} else if (axis == 1) {
							if (i < 1 || k < 1 || i > C - 1 || j > C - 1 || k > C - 1) {
								continue;
							}
							c[0] = cellv(i - 1, j, k - 1);
							c[1] = cellv(i - 1, j, k);
							c[2] = cellv(i, j, k);
							c[3] = cellv(i, j, k - 1);
						} else {
							if (i < 1 || j < 1 || i > C - 1 || j > C - 1 || k > C - 1) {
								continue;
							}
							c[0] = cellv(i - 1, j - 1, k);
							c[1] = cellv(i, j - 1, k);
							c[2] = cellv(i, j, k);
							c[3] = cellv(i - 1, j, k);
						}
						if (c[0] < 0 || c[1] < 0 || c[2] < 0 || c[3] < 0) {
							continue;
						}
						quads.push_back(Quad{ { c[0], c[1], c[2], c[3] }, d0 < 0.0f, owned_base });
					}
				}
			}
		}

		// Los ciclos c00 -> c10 -> c11 -> c01 giran en sentido antihorario
		// vistos desde +eje. Godot toma como cara frontal la que se ve en
		// sentido horario, así que con el sólido abajo se invierte el ciclo.
		auto triangles = [](const Quad &q, int t[6]) {
			if (q.solid_low) {
				const int a[6] = { q.v[0], q.v[2], q.v[1], q.v[0], q.v[3], q.v[2] };
				std::copy(a, a + 6, t);
			} else {
				const int a[6] = { q.v[0], q.v[1], q.v[2], q.v[0], q.v[2], q.v[3] };
				std::copy(a, a + 6, t);
			}
		};

		// 6) Normales: suma de las normales de cara (ponderadas por área),
		//    con los cuadriláteros de relleno incluidos.
		for (const Quad &q : quads) {
			int t[6];
			triangles(q, t);
			for (int k = 0; k < 6; k += 3) {
				const Vec3 &a = verts[t[k]].world, &b = verts[t[k + 1]].world, &c = verts[t[k + 2]].world;
				const Vec3 n = (c - a).cross(b - a); // apunta hacia el aire
				verts[t[k]].normal += n;
				verts[t[k + 1]].normal += n;
				verts[t[k + 2]].normal += n;
			}
		}

		// 7) Salida: solo los vértices que usan los cuadriláteros propios.
		const uint32_t base_index = static_cast<uint32_t>(out.indices.size());
		(void)base_index;
		auto emit = [&](int vi) -> uint32_t {
			Vertex &vx = verts[vi];
			if (vx.out < 0) {
				vx.normal = vx.normal.length() > 0.0 ? vx.normal.normalized() : vx.up;
				float rgba[4];
				vertex_color(cols, vx, rgba);
				vx.out = static_cast<int>(out.vertex_count());
				push_vertex(out, vx.world, vx.normal, rgba);
			}
			return static_cast<uint32_t>(vx.out);
		};
		std::unordered_map<uint64_t, int> boundary_edges;
		auto lateral = [&](const Vertex &a, const Vertex &b) {
			return (a.ci == b.ci && (a.ci == -1 || a.ci == N - 1)) || (a.cj == b.cj && (a.cj == -1 || a.cj == N - 1));
		};
		for (const Quad &q : quads) {
			if (!q.owned) {
				continue;
			}
			int t[6];
			triangles(q, t);
			for (int k = 0; k < 6; ++k) {
				out.indices.push_back(emit(t[k]));
			}
			for (int e = 0; e < 4; ++e) {
				const int a = q.v[e], b = q.v[(e + 1) & 3];
				if (!lateral(verts[a], verts[b])) {
					continue;
				}
				const uint64_t key64 = (static_cast<uint64_t>(std::min(a, b)) << 32) | static_cast<uint32_t>(std::max(a, b));
				// Se guarda el sentido de la primera aparición para el faldón.
				auto it = boundary_edges.find(key64);
				if (it == boundary_edges.end()) {
					boundary_edges.emplace(key64, 1);
				} else {
					++it->second;
				}
			}
		}
		// 8) Faldones en las aristas del borde lateral.
		for (const auto &[key64, count] : boundary_edges) {
			if (count != 1) {
				continue;
			}
			const int a = static_cast<int>(key64 >> 32), b = static_cast<int>(key64 & 0xffffffffu);
			add_skirt(out, static_cast<uint32_t>(verts[a].out), static_cast<uint32_t>(verts[b].out), verts[a].up,
					verts[b].up, skirt);
		}
	}

	// 9) Mar: una grilla a nivel del mar donde el terreno queda por debajo.
	if (cols.min_height < 0.5) {
		MeshBuffers &w = mesh->water;
		const int V = N + 1;
		std::vector<int> index(static_cast<size_t>(V) * V, -1);
		const float color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
		auto col_h = [&](int gi, int gj) { return cols.samples[static_cast<size_t>(gj + 1) * S + gi + 1].height; };
		auto vid = [&](int gi, int gj) -> uint32_t {
			int &slot = index[static_cast<size_t>(gj) * V + gi];
			if (slot < 0) {
				const Vec3 d = cols.directions[static_cast<size_t>(gj + 1) * S + gi + 1];
				slot = static_cast<int>(w.vertex_count());
				push_vertex(w, d * R - origin, d, color);
			}
			return static_cast<uint32_t>(slot);
		};
		std::vector<uint8_t> wet(static_cast<size_t>(N) * N, 0);
		for (int gj = 0; gj < N; ++gj) {
			for (int gi = 0; gi < N; ++gi) {
				const bool any = col_h(gi, gj) < 0.5 || col_h(gi + 1, gj) < 0.5 || col_h(gi, gj + 1) < 0.5 ||
						col_h(gi + 1, gj + 1) < 0.5;
				if (!any) {
					continue;
				}
				wet[static_cast<size_t>(gj) * N + gi] = 1;
				const uint32_t a = vid(gi, gj), b = vid(gi + 1, gj), c = vid(gi + 1, gj + 1), d = vid(gi, gj + 1);
				w.indices.insert(w.indices.end(), { a, c, b, a, d, c });
			}
		}
		auto up_of = [&](uint32_t i) {
			return (vertex_at(w, i) + origin).normalized();
		};
		for (int g = 0; g < N; ++g) {
			const std::array<std::array<int, 4>, 4> edges = { { { 0, g, 0, g + 1 }, { N, g, N, g + 1 }, { g, 0, g + 1, 0 },
					{ g, N, g + 1, N } } };
			const std::array<std::array<int, 2>, 4> cells = { { { 0, g }, { N - 1, g }, { g, 0 }, { g, N - 1 } } };
			for (int e = 0; e < 4; ++e) {
				if (!wet[static_cast<size_t>(cells[e][1]) * N + cells[e][0]]) {
					continue;
				}
				const uint32_t a = vid(edges[e][0], edges[e][1]), b = vid(edges[e][2], edges[e][3]);
				add_skirt(w, a, b, up_of(a), up_of(b), skirt);
			}
		}
	}

	// 10) Caja del contenido.
	constexpr double BIG = 1e300;
	Vec3 mn(BIG, BIG, BIG), mx(-BIG, -BIG, -BIG);
	for (const MeshBuffers *m : { &mesh->terrain, &mesh->water }) {
		for (size_t i = 0; i < m->vertex_count(); ++i) {
			grow(mn, mx, vertex_at(*m, static_cast<uint32_t>(i)) + origin);
		}
	}
	if (mn.x > mx.x) {
		mesh->bounds_min = bmin;
		mesh->bounds_max = bmax;
	} else {
		mesh->bounds_min = mn - Vec3(voxel, voxel, voxel);
		mesh->bounds_max = mx + Vec3(voxel, voxel, voxel);
	}
	mesh->build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - clock0).count();
	return mesh;
}

} // namespace tp
