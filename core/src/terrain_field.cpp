#include "tp/terrain_field.h"

#include <array>

#include <algorithm>
#include <cmath>
#include <limits>

namespace tp {

namespace {

constexpr double PI = 3.14159265358979323846;
constexpr double TAU = 2.0 * PI;
constexpr double VALLEY_SLOPE = 0.12; // pendiente media de las laderas del valle (~7°)
constexpr double MAX_VALLEY_WALL = 4000.0; // m, antes de variar por lado
constexpr double MAX_SIDE_FACTOR = 1.8; // asimetría máxima entre laderas

inline double smoothstep(double e0, double e1, double x) {
	const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
	return t * t * (3.0 - 2.0 * t);
}

inline double length2(const Vec3 &v) { return v.dot(v); }

// Color del suelo en 3D por bioma (sRGB). Más apagado que la paleta de los
// mapas: es la base hasta que el paso 4 agregue texturas y vegetación.
void ground_color(Biome b, double &r, double &g, double &bl) {
	static constexpr double C[static_cast<int>(Biome::COUNT)][3] = {
		{ 0.47, 0.44, 0.35 }, // océano (lecho)
		{ 0.88, 0.91, 0.95 }, // banquisa
		{ 0.42, 0.40, 0.31 }, // lago
		{ 0.92, 0.94, 0.97 }, // hielo
		{ 0.46, 0.46, 0.34 }, // tundra
		{ 0.18, 0.26, 0.15 }, // taiga
		{ 0.62, 0.56, 0.45 }, // desierto frío
		{ 0.47, 0.51, 0.27 }, // estepa
		{ 0.47, 0.45, 0.29 }, // matorral
		{ 0.23, 0.35, 0.15 }, // bosque templado
		{ 0.15, 0.29, 0.13 }, // selva templada
		{ 0.80, 0.68, 0.47 }, // desierto cálido
		{ 0.60, 0.56, 0.30 }, // sabana
		{ 0.26, 0.37, 0.15 }, // bosque tropical estacional
		{ 0.13, 0.28, 0.11 }, // selva tropical
	};
	const int i = std::clamp(static_cast<int>(b), 0, static_cast<int>(Biome::COUNT) - 1);
	r = C[i][0];
	g = C[i][1];
	bl = C[i][2];
}

inline uint64_t mix64(uint64_t x) {
	x ^= x >> 30;
	x *= 0xbf58476d1ce4e5b9ULL;
	x ^= x >> 27;
	x *= 0x94d049bb133111ebULL;
	x ^= x >> 31;
	return x;
}

inline double hash01(uint64_t seed, uint64_t a, uint64_t b) {
	return static_cast<double>(mix64(seed ^ mix64(a * 0x9E3779B97F4A7C15ULL + b)) >> 11) * (1.0 / 9007199254740992.0);
}

// Envolvente que lleva un desvío a cero en ambos extremos de un tramo.
inline double envelope(double s, double length, double ramp) {
	ramp = std::max(1e-6, std::min(ramp, 0.5 * length));
	return smoothstep(0.0, ramp, s) * smoothstep(0.0, ramp, length - s);
}

double wander_offset(const RiverSegment &seg, double s) {
	return seg.wander_amp * envelope(s, seg.length, 0.5 * seg.length) *
			std::sin(TAU * s / seg.wander_wavelength + seg.phase0);
}

double meander_offset(const RiverSegment &seg, double s) {
	// Onda con fase y amplitud que varían lentamente: meandros irregulares,
	// unos más cerrados y otros más abiertos, en vez de una sinusoide pura.
	const double x = TAU * s / seg.meander_wavelength;
	const double phase = x + 1.4 * std::sin(0.23 * x + seg.phase2) + 0.6 * std::sin(0.51 * x + seg.phase0);
	const double amp = 0.65 + 0.35 * std::sin(0.17 * x + seg.phase1 * 1.7);
	const double wave = std::sin(phase + seg.phase1) + 0.18 * std::sin(2.0 * phase + seg.phase2);
	return seg.meander_amp * envelope(s, seg.length, seg.meander_wavelength) * amp * wave / 1.1;
}

// Proyección de P sobre el eje del tramo: longitud de arco s y distancia
// lateral con signo. Devuelve el cuadrado de la distancia al eje.
double project(const RiverSegment &seg, const Vec3 &P, double &s, double &lateral, Vec3 *axis = nullptr,
		Vec3 *side_out = nullptr, double max_distance = std::numeric_limits<double>::max()) {
	constexpr int SEGS = RiverSegment::POINTS - 1;
	double dist[SEGS], arc[SEGS];
	Vec3 foot[SEGS];
	double best2 = std::numeric_limits<double>::max();
	int kb = 0;
	for (int k = 0; k < SEGS; ++k) {
		const Vec3 &a = seg.p[k];
		const Vec3 &ab = seg.ab[k];
		const double u = std::clamp((P - a).dot(ab) * seg.inv_len2[k], 0.0, 1.0);
		foot[k] = a + ab * u;
		dist[k] = length2(P - foot[k]); // al cuadrado por ahora
		arc[k] = seg.arc[k] + u * (seg.arc[k + 1] - seg.arc[k]);
		if (dist[k] < best2) {
			best2 = dist[k];
			kb = k;
		}
	}
	const double best = std::sqrt(best2);
	if (best >= max_distance) {
		return best * best;
	}
	const Vec3 *sides = seg.side.data();
	// Distancia real con el signo del lado: si la proyección cae en un
	// extremo, la distancia no es solo la perpendicular (si no, el cauce se
	// prolongaría en línea recta más allá del tramo).
	lateral = (P - foot[kb]).dot(sides[kb]) >= 0.0 ? best : -best;
	// La longitud de arco y el punto del eje se promedian con pesos suaves
	// entre los subtramos más cercanos: en el lado de adentro de una curva el
	// más cercano cambia de golpe y eso dejaba costuras lejos del eje.
	const double tau = 5.0 + 0.5 * best;
	double sw = 0.0, ss = 0.0;
	Vec3 sa, sd;
	const double limit2 = (best + tau) * (best + tau);
	for (int k = 0; k < SEGS; ++k) {
		if (dist[k] >= limit2) {
			continue;
		}
		const double w = 1.0 - (std::sqrt(dist[k]) - best) / tau;
		if (w <= 0.0) {
			continue;
		}
		sw += w;
		ss += w * arc[k];
		sa += foot[k] * w;
		sd += sides[k] * w;
	}
	s = ss / sw;
	if (axis) {
		*axis = sa / sw;
	}
	if (side_out) {
		*side_out = sd.normalized();
	}
	return best * best;
}

// Distancia a una curva desplazada lateralmente por offset(s):
// |lat - off| / sqrt(1 + off'^2), con la derivada por diferencias.
template <typename F>
double offset_distance(double s, double lateral, F &&offset, double &off) {
	const double h = 1.0;
	off = offset(s);
	const double slope = (offset(s + h) - offset(s - h)) / (2.0 * h);
	return std::abs(lateral - off) / std::sqrt(1.0 + slope * slope);
}

} // namespace

TerrainSource::TerrainSource(std::shared_ptr<const CubeSphere> grid, const DrainageSimulator &drainage,
		const ClimateSimulator *climate, const TerrainParams &params) :
		grid_(std::move(grid)), params_(params), noise_(params.seed * 0xD6E8FEB86659FD93ULL + 0x51ED27) {
	const CubeSphere &g = *grid_;
	radius_ = g.radius();
	const uint32_t n = g.cell_count();
	spacing_m_ = std::sqrt(4.0 * PI * radius_ * radius_ / n);
	// Núcleo de 1,2 espaciados medios: todo punto de una celda queda cubierto
	// por la celda y sus 8 vecinas, y ninguna celda más lejana entra, así que
	// la interpolación es continua (ver la prueba de continuidad).
	const double kernel = 1.2 * spacing_m_ / radius_;
	kernel_inv2_ = 1.0 / (kernel * kernel);

	base_height_.resize(n);
	color_.resize(static_cast<size_t>(n) * 3);
	biome_.resize(n);
	ocean_.resize(n);
	for (uint32_t c = 0; c < n; ++c) {
		ocean_[c] = drainage.is_ocean(c) ? 1 : 0;
		base_height_[c] = static_cast<float>(ocean_[c] ? drainage.height(c) : drainage.surface(c));
		Biome b = ocean_[c] ? Biome::OCEAN : Biome::TEMPERATE_GRASSLAND;
		if (climate) {
			b = climate->biome(c);
		}
		biome_[c] = static_cast<uint8_t>(b);
		double r, gg, bl;
		ground_color(b, r, gg, bl);
		color_[c * 3 + 0] = static_cast<float>(r);
		color_[c * 3 + 1] = static_cast<float>(gg);
		color_[c * 3 + 2] = static_cast<float>(bl);
	}

	// Rotaciones aleatorias por octava para que la grilla del ruido no se
	// alinee entre octavas.
	Pcg32 rng(params.seed, 0x7E44A1ULL);
	for (int o = 0; o < OCTAVES; ++o) {
		double q0 = rng.next_double() * 2 - 1, q1 = rng.next_double() * 2 - 1;
		double q2 = rng.next_double() * 2 - 1, q3 = rng.next_double() * 2 - 1;
		const double ql = std::sqrt(q0 * q0 + q1 * q1 + q2 * q2 + q3 * q3) + 1e-12;
		q0 /= ql;
		q1 /= ql;
		q2 /= ql;
		q3 /= ql;
		rotation_[o] = { 1 - 2 * (q2 * q2 + q3 * q3), 2 * (q1 * q2 - q0 * q3), 2 * (q1 * q3 + q0 * q2),
			2 * (q1 * q2 + q0 * q3), 1 - 2 * (q1 * q1 + q3 * q3), 2 * (q2 * q3 - q0 * q1),
			2 * (q1 * q3 - q0 * q2), 2 * (q2 * q3 + q0 * q1), 1 - 2 * (q1 * q1 + q2 * q2) };
		offset_[o] = Vec3(rng.next_double() * 256.0, rng.next_double() * 256.0, rng.next_double() * 256.0);
	}

	// Piedemonte: cerca de una montaña el terreno se levanta en colinas. Se
	// propaga la altura de las montañas hacia afuera, perdiendo un quinto por
	// anillo de celdas, y la diferencia con la altura propia da la amplitud.
	{
		std::vector<float> reach(n), next(n);
		for (uint32_t c = 0; c < n; ++c) {
			reach[c] = ocean_[c] ? 0.0f : std::max(base_height_[c], 0.0f);
		}
		for (int ring = 0; ring < 5; ++ring) {
			for (uint32_t c = 0; c < n; ++c) {
				float m = reach[c];
				const auto &nb = g.neighbors(c);
				for (uint8_t k = 0; k < nb.count; ++k) {
					m = std::max(m, 0.8f * reach[nb.cell[k]]);
				}
				next[c] = m;
			}
			reach.swap(next);
		}
		foothill_.assign(n, 0.0f);
		for (uint32_t c = 0; c < n; ++c) {
			if (ocean_[c]) {
				continue;
			}
			const double own = std::max(static_cast<double>(base_height_[c]), 0.0);
			const double lift = std::max(0.0, static_cast<double>(reach[c]) - own);
			// Más bajo cerca de la costa, para no levantar playas.
			const double coast = smoothstep(5.0, 120.0, own);
			foothill_[c] = static_cast<float>(std::min(MAX_FOOTHILL_AMP, 0.4 * lift) * coast);
		}
	}

	min_base_ = 0.0;
	for (const float h : base_height_) {
		min_base_ = std::min(min_base_, static_cast<double>(h));
	}

	build_rivers(drainage);
}

std::shared_ptr<TerrainSource> TerrainSource::with_rivers(const DrainageSimulator &drainage) const {
	auto copy = std::make_shared<TerrainSource>(*this);
	copy->build_rivers(drainage);
	return copy;
}

double TerrainSource::river_width(double q) const {
	return std::clamp(params_.river_width_coeff * std::sqrt(std::max(q, 0.0)), 1.5, 4000.0);
}

double TerrainSource::river_depth(double q) const {
	return std::clamp(params_.river_depth_coeff * std::pow(std::max(q, 0.0), 0.4), 0.4, 80.0);
}

double TerrainSource::detail_amplitude(double macro_h) const {
	const double a = macro_h >= 0.0 ? 25.0 + 0.22 * std::min(macro_h, 7000.0) : 35.0;
	return a * params_.detail_scale;
}

void TerrainSource::build_rivers(const DrainageSimulator &drainage) {
	const CubeSphere &g = *grid_;
	const uint32_t n = g.cell_count();
	rivers_.assign(n, RiverCell{});
	for (uint32_t c = 0; c < n; ++c) {
		RiverCell &rc = rivers_[c];
		if (ocean_[c]) {
			continue;
		}
		rc.receiver = drainage.receiver(c);
		rc.discharge = static_cast<float>(drainage.discharge(c));
		rc.bank = static_cast<float>(drainage.surface(c));
	}
	// Donante principal: el afluente de mayor caudal (da la tangente de entrada).
	for (uint32_t c = 0; c < n; ++c) {
		const uint32_t r = rivers_[c].receiver;
		if (r == DrainageSimulator::NO_CELL || ocean_[r]) {
			continue;
		}
		const uint32_t d = rivers_[r].main_donor;
		if (d == DrainageSimulator::NO_CELL || rivers_[d].discharge < rivers_[c].discharge) {
			rivers_[r].main_donor = c;
		}
	}
	// Alcance máximo (para saber qué celdas revisar alrededor de un chunk).
	max_reach_ = 0.0;
	max_valley_ = 0.0;
	for (uint32_t c = 0; c < n; ++c) {
		if (rivers_[c].receiver == DrainageSimulator::NO_CELL || rivers_[c].discharge < params_.river_min_discharge) {
			continue;
		}
		RiverSegment seg;
		if (make_segment(c, 0.0, seg)) {
			max_valley_ = std::max(max_valley_, seg.valley_outer);
			max_reach_ = std::max(max_reach_, 1.6 * seg.valley_inner + 1.5 * seg.width + 1.5 * MAX_SIDE_FACTOR * MAX_VALLEY_WALL + seg.wander_amp);
		}
	}
}

bool TerrainSource::make_segment(uint32_t c, double voxel_m, RiverSegment &seg) const {
	const RiverCell &rc = rivers_[c];
	const uint32_t r = rc.receiver;
	if (ocean_[c] || r == DrainageSimulator::NO_CELL || rc.discharge < params_.river_min_discharge) {
		return false;
	}
	const CubeSphere &g = *grid_;
	const double q = rc.discharge;
	seg.cell = c;
	seg.discharge = q;
	seg.width = river_width(q);
	seg.depth = river_depth(q);

	const double amp = detail_amplitude(base_height_[c]);
	const double meander = std::max(0.0, params_.meander_amount);
	seg.meander_wavelength = 11.0 * seg.width;
	seg.meander_amp = meander * 0.25 * seg.meander_wavelength * (0.7 + 0.3 * hash01(params_.seed, c, 1));
	seg.valley_inner = seg.meander_amp + 1.5 * seg.width;
	seg.valley_outer = seg.valley_inner + std::max(80.0, 3.0 * seg.width) + 0.35 * amp;

	// Filtro por nivel de detalle: el valle tiene que medir un par de vóxeles
	// y el cauce al menos uno.
	if (voxel_m > 0.0 && seg.valley_outer < 2.0 * voxel_m) {
		return false;
	}
	seg.channel = voxel_m <= 0.0 || seg.width >= voxel_m;

	// Eje: Catmull-Rom entre los centros de c y r, con tangentes del donante
	// principal y del receptor del receptor.
	const Vec3 p1 = g.center(c);
	const Vec3 p2 = g.center(r);
	const Vec3 p0 = rc.main_donor != DrainageSimulator::NO_CELL ? g.center(rc.main_donor) : (p1 * 2.0 - p2).normalized();
	const uint32_t rr = ocean_[r] ? DrainageSimulator::NO_CELL : rivers_[r].receiver;
	const Vec3 p3 = rr != DrainageSimulator::NO_CELL ? g.center(rr) : (p2 * 2.0 - p1).normalized();
	for (int k = 0; k < RiverSegment::POINTS; ++k) {
		const double t = static_cast<double>(k) / (RiverSegment::POINTS - 1);
		const double t2 = t * t, t3 = t2 * t;
		const Vec3 v = (p1 * 2.0 + (p2 - p0) * t + (p0 * 2.0 - p1 * 5.0 + p2 * 4.0 - p3) * t2 +
							   (p1 * 3.0 - p0 - p2 * 3.0 + p3) * t3) *
				0.5;
		seg.p[k] = v.normalized() * radius_;
	}
	auto measure = [&seg]() {
		seg.arc[0] = 0.0;
		for (int k = 1; k < RiverSegment::POINTS; ++k) {
			seg.arc[k] = seg.arc[k - 1] + (seg.p[k] - seg.p[k - 1]).length();
		}
		seg.length = seg.arc[RiverSegment::POINTS - 1];
	};
	measure();
	seg.up = (p1 + p2).normalized();

	seg.wander_wavelength = seg.length / 1.2;
	seg.wander_amp = meander * 0.05 * seg.length;
	seg.phase0 = TAU * hash01(params_.seed, c, 2);
	seg.phase1 = TAU * hash01(params_.seed, c, 3);
	seg.phase2 = TAU * hash01(params_.seed, c, 4);

	// El desvío amplio se incorpora a la geometría del eje (y no como un
	// corrimiento según la longitud de arco), así la distancia al eje es
	// continua también lejos de él, en las curvas.
	std::array<Vec3, RiverSegment::POINTS> moved = seg.p;
	for (int k = 1; k + 1 < RiverSegment::POINTS; ++k) {
		const Vec3 tangent = seg.p[k + 1] - seg.p[k - 1];
		const Vec3 side = tangent.cross(seg.up).normalized();
		moved[k] = (seg.p[k] + side * wander_offset(seg, seg.arc[k])).normalized() * radius_;
	}
	seg.p = moved;
	measure();
	for (int k = 0; k + 1 < RiverSegment::POINTS; ++k) {
		seg.ab[k] = seg.p[k + 1] - seg.p[k];
		seg.inv_len2[k] = 1.0 / std::max(1e-9, length2(seg.ab[k]));
		seg.side[k] = seg.ab[k].cross(seg.up).normalized();
	}
	seg.source = rc.main_donor == DrainageSimulator::NO_CELL;
	seg.discharge_down = ocean_[r] ? q : std::max(q, static_cast<double>(rivers_[r].discharge));

	seg.bank0 = rc.bank;
	seg.bank1 = ocean_[r] ? 0.0 : rivers_[r].bank;
	seg.bank1 = std::min(seg.bank1, seg.bank0);

	seg.bound_center = seg.p[RiverSegment::POINTS / 2];
	double br = 0.0;
	for (const Vec3 &pt : seg.p) {
		br = std::max(br, (pt - seg.bound_center).length());
	}
	seg.axis_radius = br;
	seg.bound_radius = br + 1.6 * seg.valley_inner + 1.5 * seg.width + 1.5 * MAX_SIDE_FACTOR * MAX_VALLEY_WALL;
	return true;
}

void TerrainSource::gather_rivers(const Vec3 &center_dir, double radius_m, double voxel_m,
		std::vector<RiverSegment> &out) const {
	out.clear();
	if (voxel_m > 0.0 && max_valley_ < 2.0 * voxel_m) {
		return; // a este nivel de detalle ningún río se vería
	}
	const CubeSphere &g = *grid_;
	const Vec3 cdir = center_dir.normalized();
	const Vec3 cpos = cdir * radius_;
	// Un tramo une centros vecinos (a lo sumo ~1,5 espaciados): si influye en
	// el casquete, su celda de origen está a menos de este radio.
	const double reach = radius_m + max_reach_ + 1.6 * spacing_m_;
	const double reach_unit2 = (reach / radius_) * (reach / radius_);

	std::vector<uint32_t> visited;
	std::vector<uint32_t> queue;
	const uint32_t start = g.locate(cdir);
	queue.push_back(start);
	visited.push_back(start);
	constexpr size_t MAX_CELLS = 8192;
	for (size_t qi = 0; qi < queue.size() && visited.size() < MAX_CELLS; ++qi) {
		const uint32_t c = queue[qi];
		RiverSegment seg;
		if (make_segment(c, voxel_m, seg)) {
			if ((seg.bound_center - cpos).length() <= seg.bound_radius + radius_m) {
				make_profile(seg);
				out.push_back(seg);
			}
		}
		const auto &nb = g.neighbors(c);
		for (uint8_t k = 0; k < nb.count; ++k) {
			const uint32_t o = nb.cell[k];
			if (std::find(visited.begin(), visited.end(), o) != visited.end()) {
				continue;
			}
			visited.push_back(o);
			if (length2(g.center(o) - cdir) <= reach_unit2) {
				queue.push_back(o);
			}
		}
	}
	std::sort(out.begin(), out.end(),
			[](const RiverSegment &a, const RiverSegment &b) { return a.discharge < b.discharge; });
}

double TerrainSource::macro_height(const Vec3 &dir, float *rgb, double *foothill) const {
	const CubeSphere &g = *grid_;
	const Vec3 u = dir.normalized();
	const uint32_t c = g.locate(u);
	double sw = 0.0, sh = 0.0, sr = 0.0, sg = 0.0, sb = 0.0, sf = 0.0;
	auto add = [&](uint32_t cell) {
		const double q = length2(u - g.center(cell)) * kernel_inv2_;
		if (q >= 1.0) {
			return;
		}
		const double a = 1.0 - q;
		const double w = a * a * a;
		sw += w;
		sh += w * base_height_[cell];
		sf += w * foothill_[cell];
		if (rgb) {
			sr += w * color_[cell * 3 + 0];
			sg += w * color_[cell * 3 + 1];
			sb += w * color_[cell * 3 + 2];
		}
	};
	add(c);
	const auto &nb = g.neighbors(c);
	for (uint8_t k = 0; k < nb.count; ++k) {
		add(nb.cell[k]);
	}
	if (sw <= 0.0) {
		// No debería pasar: la celda que contiene el punto siempre pesa.
		if (rgb) {
			rgb[0] = color_[c * 3];
			rgb[1] = color_[c * 3 + 1];
			rgb[2] = color_[c * 3 + 2];
		}
		if (foothill) {
			*foothill = foothill_[c];
		}
		return base_height_[c];
	}
	if (foothill) {
		*foothill = sf / sw;
	}
	if (rgb) {
		rgb[0] = static_cast<float>(sr / sw);
		rgb[1] = static_cast<float>(sg / sw);
		rgb[2] = static_cast<float>(sb / sw);
	}
	return sh / sw;
}

namespace {
inline double profile_at(const std::array<float, RiverSegment::PROFILE> &a, double s, double length) {
	const double x = std::clamp(s / std::max(length, 1e-9), 0.0, 1.0) * (RiverSegment::PROFILE - 1);
	const int i = std::min(static_cast<int>(x), RiverSegment::PROFILE - 2);
	const double f = x - i;
	return a[i] + (a[i + 1] - a[i]) * f;
}
} // namespace

void TerrainSource::make_profile(RiverSegment &seg) const {
	int k = 0;
	for (int i = 0; i < RiverSegment::PROFILE; ++i) {
		const double s = seg.length * i / (RiverSegment::PROFILE - 1);
		while (k + 2 < RiverSegment::POINTS && seg.arc[k + 1] < s) {
			++k;
		}
		const double span = std::max(1e-9, seg.arc[k + 1] - seg.arc[k]);
		const double f = std::clamp((s - seg.arc[k]) / span, 0.0, 1.0);
		const Vec3 c = seg.p[k] + (seg.p[k + 1] - seg.p[k]) * f;
		seg.prof_smooth[i] = static_cast<float>(smooth_height(c.normalized()));
		seg.prof_valley[i] = static_cast<float>(noise_.sample(c * (1.0 / 3000.0) + Vec3(-7.9, 21.4, 3.3)));
		seg.prof_side[i] = static_cast<float>(noise_.sample(c * (1.0 / 5000.0) + Vec3(13.1, -2.7, 44.6)));
		seg.prof_wall[i] = static_cast<float>(noise_.sample(c * (1.0 / 1700.0) + Vec3(4.4, -15.2, 9.8)));
	}
	seg.has_profile = true;
}

double TerrainSource::smooth_height(const Vec3 &dir) const {
	const double base = macro_height(dir);
	return base + detail(dir, base, 1250.0); // solo octavas de 2,5 km o más
}

double TerrainSource::foothills(const Vec3 &P, double amplitude, double voxel_m) const {
	if (amplitude < 0.5) {
		return 0.0;
	}
	// Lomas de unos 7 y 3 km con forma de domo (smoothstep del ruido) y una
	// ondulación más chica. Siempre suma, para que el piedemonte quede alto.
	auto octave = [&](double lambda, const Vec3 &off) {
		return noise_.sample(P * (1.0 / lambda) + off);
	};
	double v = 0.2;
	if (7000.0 >= 2.0 * voxel_m) {
		v += 0.6 * smoothstep(-0.35, 0.4, octave(7000.0, Vec3(17.3, -40.1, 8.6)));
	}
	if (3000.0 >= 2.0 * voxel_m) {
		v += 0.35 * smoothstep(-0.3, 0.45, octave(3000.0, Vec3(-23.8, 12.9, 61.2)));
	}
	if (1200.0 >= 2.0 * voxel_m) {
		v += 0.15 * (0.5 + 0.5 * octave(1200.0, Vec3(5.5, 77.7, -31.4)));
	}
	return amplitude * v;
}

double TerrainSource::detail(const Vec3 &dir, double macro_h, double voxel_m, double *fine) const {
	const double amplitude = detail_amplitude(macro_h);
	const double mountains = smoothstep(600.0, 2500.0, macro_h);
	const Vec3 P = dir * radius_;
	double sum = 0.0, fine_sum = 0.0;
	double amp = amplitude;
	double lambda = 40000.0;
	bool small_scales = false;
	for (int o = 0; o < OCTAVES; ++o) {
		if (lambda < 2.0 * voxel_m) {
			break;
		}
		const Vec3 x = P * (1.0 / lambda);
		const auto &m = rotation_[o];
		const Vec3 q(m[0] * x.x + m[1] * x.y + m[2] * x.z, m[3] * x.x + m[4] * x.y + m[5] * x.z,
				m[6] * x.x + m[7] * x.y + m[8] * x.z);
		double v = noise_.sample(q + offset_[o]);
		if (lambda >= 2400.0) {
			// Octavas grandes: crestas en zonas altas.
			const double ridge = 1.0 - 2.0 * std::abs(v);
			v += (ridge - v) * mountains;
			sum += amp * v;
			amp *= 0.5;
		} else {
			if (!small_scales) {
				// Lomadas y ondulaciones a escala humana: no dependen solo de
				// la amplitud grande, para que una llanura no sea una mesa.
				small_scales = true;
				amp = 0.12 * amplitude + 2.0 * params_.detail_scale;
			}
			sum += amp * v;
			fine_sum += amp * v;
			amp *= 0.62; // rugosidad fractal (H ~ 0,7) en escalas chicas
		}
		lambda *= 0.5;
	}
	if (fine) {
		*fine = fine_sum;
	}
	return sum;
}

ColumnSample TerrainSource::column(const Vec3 &dir, double voxel_m, const std::vector<RiverSegment> &rivers) const {
	ColumnSample out;
	const Vec3 u = dir.normalized();
	float rgb[3];
	double foothill_amp = 0.0;
	const double base = macro_height(u, rgb, &foothill_amp);
	out.r = rgb[0];
	out.g = rgb[1];
	out.b = rgb[2];
	const Vec3 P = u * radius_;
	// El relieve se separa en una parte suave (macro, octavas grandes y
	// piedemonte) y la ondulación fina. Los valles se excavan en la parte
	// suave y la fina se vuelve a sumar con un peso que crece con la distancia
	// al cauce: así el fondo del valle no queda artificialmente liso.
	double fine = 0.0;
	const double natural = base + detail(u, base, voxel_m, &fine) + foothills(P, foothill_amp, voxel_m);
	double h = natural - fine; // parte suave
	double fine_weight = 1.0, fine_limit = 1e4, fine_gain = 1.0; // ondulación fina en los valles
	// Cauces que pasan por este punto: lecho y peso del perfil.
	std::array<double, 8> beds{}, bed_weights{};
	int bed_count = 0;

	// Cota de la ondulación fina (escalas < 2,5 km) para el descarte rápido.
	const double fine_scale = 0.12 * detail_amplitude(base) + 2.0 * params_.detail_scale;
	const double fine_bound = 2.7 * fine_scale;
	for (const RiverSegment &seg : rivers) {
		if (length2(P - seg.bound_center) > seg.bound_radius * seg.bound_radius) {
			continue;
		}
		// Descarte rápido con una cota del ancho del valle: el desnivel hasta el
		// fondo no supera el desnivel a la ribera ni la ondulación fina.
		const double dh = std::max(std::abs(natural - seg.bank0), std::abs(natural - seg.bank1)) + fine_bound + 65.0;
		const double reach = 1.6 * seg.valley_inner + 1.5 * seg.width +
				1.5 * MAX_SIDE_FACTOR * std::clamp(dh / VALLEY_SLOPE, seg.valley_outer - seg.valley_inner, MAX_VALLEY_WALL);
		const double rr = reach + seg.axis_radius;
		if (length2(P - seg.bound_center) >= rr * rr) {
			continue;
		}
		double s = 0.0, lateral = 0.0;
		Vec3 axis, side;
		if (project(seg, P, s, lateral, &axis, &side, reach) >= reach * reach) {
			continue;
		}
		const double d_valley = std::abs(lateral);
		const double lat2 = lateral;
		const Vec3 centre = axis; // punto del eje del valle (m)

		// Variaciones suaves a lo largo del río, tomadas de ruido 3D sobre el
		// eje: así son continuas entre tramos. Ancho del cauce, ancho del fondo
		// del valle y asimetría entre las dos laderas.
		const double nv = profile_at(seg.prof_valley, s, seg.length);
		const double na = profile_at(seg.prof_side, s, seg.length);
		const double nl = profile_at(seg.prof_wall, s, seg.length);
		const double inner = std::max(seg.meander_amp + 1.5 * seg.width, seg.valley_inner * std::clamp(0.8 + 1.0 * nv, 0.5, 1.6));
		const double perp = (P - centre).dot(side);
		const double side_factor = std::clamp(1.0 + 1.2 * na * std::tanh(perp / 150.0), 0.45, MAX_SIDE_FACTOR);
		if (d_valley >= inner + MAX_VALLEY_WALL * side_factor * 1.5) {
			continue;
		}
		// En la cabecera el valle y el cauce nacen de a poco.
		const double fade = seg.source ? smoothstep(0.0, 0.7 * seg.length, s) : 1.0;

		// Nivel de la ribera: baja de una celda a la siguiente, pero nunca queda
		// por encima del relieve suave del lugar. Así el río no corre sobre un
		// terraplén cuando el terreno de alrededor es más bajo.
		const double bank_line = seg.bank0 + (seg.bank1 - seg.bank0) * std::clamp(s / seg.length, 0.0, 1.0);
		const double smooth_here = profile_at(seg.prof_smooth, s, seg.length);
		// Un río chico no labra un cañón: la incisión máxima crece con el caudal.
		// Cerca de la confluencia se acerca a la del río que lo recibe, para que
		// los afluentes no queden colgados sobre el valle principal.
		const double q_here = seg.discharge + (seg.discharge_down - seg.discharge) * smoothstep(0.5 * seg.length, seg.length, s);
		const double incision = (20.0 + 12.0 * std::pow(q_here, 0.35)) * (0.25 + 0.75 * fade);
		const double bank = std::max(std::min(bank_line, smooth_here), smooth_here - incision);

		// Fondo del valle al nivel de la ribera. Las laderas se ensanchan con el
		// desnivel (pendiente media ~7°) y usan una curva suave en los dos
		// extremos.
		const double floor_level = bank;
		const double wall = std::clamp(std::abs(h - floor_level) / VALLEY_SLOPE,
									seg.valley_outer - seg.valley_inner, MAX_VALLEY_WALL) *
				side_factor * std::clamp(1.0 + 0.8 * nl, 0.6, 1.5);
		const double x = std::clamp((d_valley - inner) / wall, 0.0, 1.0);
		const double t = x * x * x * (x * (x * 6.0 - 15.0) + 10.0); // smootherstep
		const double influence = (1.0 - t) * fade;
		const double carved = std::max(0.0, h - floor_level) * influence; // cuánto se excava acá
		if (floor_level <= h) {
			h += (floor_level - h) * influence;
		} else if (h > 0.0) {
			// Hondonadas dentro del valle: se rellenan apenas, sin formar diques.
			h += (floor_level - h) * influence * 0.3;
		}

		// Ondulación fina dentro del valle: casi nula junto al cauce (la faja
		// de meandros) y completa al llegar al borde del valle. Además se
		// limita su altura cerca del río para no formar diques ni pozos.
		if (influence > 0.0) {
			const double belt = 0.4 * seg.meander_amp + 0.6 * seg.width;
			const double away = std::max(0.0, d_valley - belt);
			const double grow = 1.0 - std::exp(-away / (120.0 + 0.25 * (inner - belt)));
			const double weight = 0.3 + 0.7 * grow;
			const double limit = 3.0 + 0.2 * away;
			// Con varios valles superpuestos manda el cauce más cercano.
			fine_weight = std::min(fine_weight, 1.0 - influence * (1.0 - weight));
			fine_limit = std::min(fine_limit, limit + (1.0 - influence) * 1e4);
			// Donde se excavó mucho también se borró relieve grande, así que la
			// ondulación vuelve más marcada (proporcional a lo excavado).
			fine_gain = std::max(fine_gain, 1.0 + std::min(1.5, 0.05 * carved / fine_scale));
		}

		if (seg.channel && d_valley < seg.meander_amp + 1.5 * seg.width) {
			// Ancho y profundidad del cauce varían a lo largo del río.
			// Primero una sola evaluación del meandro: |lat - off| es a lo sumo
			// ~2,5 veces la distancia real (pendiente máxima de la onda), así que
			// si está lejos no hace falta la corrección por pendiente.
			const double off0 = meander_offset(seg, s);
			const double half_max = 0.6 * 1.5 * seg.width;
			if (std::abs(lat2 - off0) >= 2.5 * half_max) {
				continue;
			}
			const double nw = noise_.sample(centre * (1.0 / (8.0 * seg.width + 400.0)) + Vec3(31.7, 5.3, -12.1));
			const double width = seg.width * std::clamp(1.0 + 0.8 * nw, 0.6, 1.5);
			const double depth = seg.depth * std::clamp(1.0 + 0.6 * nw, 0.7, 1.35) * (0.3 + 0.7 * fade);
			const double slope = (meander_offset(seg, s + 1.0) - meander_offset(seg, s - 1.0)) * 0.5;
			const double d_channel = std::abs(lat2 - off0) / std::sqrt(1.0 + slope * slope);
			// Barrancas suaves: el perfil (1 - k²)² no tiene escalón en el borde.
			const double half = 0.6 * width;
			if (d_channel < half) {
				const double k = d_channel / half;
				const double q = 1.0 - k * k;
				const double w = q * q;
				if (bed_count < static_cast<int>(beds.size())) {
					beds[bed_count] = bank - depth * w;
					bed_weights[bed_count] = w;
					++bed_count;
				}
				out.wet = std::max(out.wet, static_cast<float>(std::min(1.0, 1.6 * q)));
			}
		}
	}
	h += fine_limit * std::tanh(fine * fine_weight * fine_gain / fine_limit);
	// El cauce se mezcla con el terreno con el mismo perfil suave: en el centro
	// queda el lecho y en el borde el terreno tal cual, sin escalón aunque la
	// ondulación fina deje la orilla más alta o más baja que la ribera.
	double lowest = h;
	for (int i = 0; i < bed_count; ++i) {
		lowest = std::min(lowest, h + (beds[i] - h) * bed_weights[i]);
	}
	out.height = lowest;
	return out;
}

bool TerrainSource::touches_river(const Vec3 &center, double radius) const {
	const double r = center.length();
	if (r <= 0.0) {
		return false;
	}
	const Vec3 dir = center / r;
	std::vector<RiverSegment> rivers;
	gather_rivers(dir, radius, 0.0, rivers);
	const Vec3 P = dir * radius_;
	for (const RiverSegment &seg : rivers) {
		if (!seg.channel) {
			continue;
		}
		double s = 0.0, lateral = 0.0;
		project(seg, P, s, lateral);
		double off = 0.0;
		const double d = offset_distance(s, lateral, [&](double x) { return meander_offset(seg, x); }, off);
		if (d > 0.9 * seg.width + radius) {
			continue;
		}
		const double bank_line = seg.bank0 + (seg.bank1 - seg.bank0) * std::clamp(s / seg.length, 0.0, 1.0);
		const double bank = std::min(bank_line, smooth_height(dir));
		const double altitude = r - radius_;
		if (altitude - radius < bank + 2.0 && altitude + radius > bank - seg.depth - 2.0) {
			return true;
		}
	}
	return false;
}

Vec3 TerrainSource::find_spawn_direction() const {
	const uint32_t n = grid_->cell_count();
	uint32_t best = DrainageSimulator::NO_CELL;
	double best_score = -1.0;
	for (int pass = 0; pass < 2 && best == DrainageSimulator::NO_CELL; ++pass) {
		for (uint32_t c = 0; c < n; ++c) {
			if (ocean_[c] || rivers_[c].receiver == DrainageSimulator::NO_CELL) {
				continue;
			}
			const double q = rivers_[c].discharge;
			const double h = base_height_[c];
			const Biome b = static_cast<Biome>(biome_[c]);
			if (pass == 0) {
				const bool nice = b == Biome::TEMPERATE_FOREST || b == Biome::TEMPERATE_GRASSLAND ||
						b == Biome::SHRUBLAND || b == Biome::TEMPERATE_RAINFOREST || b == Biome::SAVANNA ||
						b == Biome::TROPICAL_SEASONAL_FOREST || b == Biome::BOREAL_FOREST;
				if (!nice || q < 200.0 || q > 3000.0 || h < 30.0 || h > 900.0) {
					continue;
				}
			}
			const double score = pass == 0 ? q : -std::abs(q - 500.0);
			if (score > best_score) {
				best_score = score;
				best = c;
			}
		}
	}
	return best == DrainageSimulator::NO_CELL ? Vec3(0, 1, 0) : grid_->center(best);
}

double apply_edits(double density, const Vec3 &p, const EditList &edits, const std::vector<uint32_t> &which) {
	for (const uint32_t i : which) {
		const TerrainEdit &e = edits[i];
		const double d = (p - e.center).length() - e.radius;
		const double k = 0.2 * e.radius;
		if (e.add) {
			// Unión suave: min(density, d).
			const double h = std::max(k - std::abs(density - d), 0.0) / k;
			density = std::min(density, d) - h * h * k * 0.25;
		} else {
			// Resta suave: max(density, -d).
			const double h = std::max(k - std::abs(density + d), 0.0) / k;
			density = std::max(density, -d) + h * h * k * 0.25;
		}
	}
	return density;
}

RayHit raycast_terrain(const TerrainSource &source, const EditList &edits, const Vec3 &origin, const Vec3 &direction,
		double max_distance, double voxel_m) {
	RayHit hit;
	const Vec3 dir = direction.normalized();
	const double R = source.radius();
	const Vec3 mid = origin + dir * (0.5 * max_distance);
	std::vector<RiverSegment> rivers;
	source.gather_rivers(mid, 0.5 * max_distance + 10.0, voxel_m, rivers);
	std::vector<uint32_t> which;
	for (uint32_t i = 0; i < edits.size(); ++i) {
		const TerrainEdit &e = edits[i];
		if ((e.center - mid).length() <= 0.5 * max_distance + e.radius * 1.3 + 1.0) {
			which.push_back(i);
		}
	}
	auto density = [&](const Vec3 &p) {
		const double r = p.length();
		const ColumnSample col = source.column(p, voxel_m, rivers);
		return apply_edits(r - (R + col.height), p, edits, which);
	};

	double t = 0.0;
	double d0 = density(origin);
	if (d0 <= 0.0) {
		hit.hit = true;
		hit.position = origin;
		hit.normal = origin.normalized();
		return hit;
	}
	while (t < max_distance) {
		// La densidad no es una distancia exacta (pendientes), así que se
		// avanza con prudencia y se refina por bisección.
		const double step = std::clamp(0.4 * d0, 0.25 * std::max(voxel_m, 0.5), 50.0);
		const double t1 = std::min(t + step, max_distance);
		const double d1 = density(origin + dir * t1);
		if (d1 <= 0.0) {
			double a = t, b = t1;
			for (int i = 0; i < 24; ++i) {
				const double m = 0.5 * (a + b);
				if (density(origin + dir * m) > 0.0) {
					a = m;
				} else {
					b = m;
				}
			}
			hit.hit = true;
			hit.distance = b;
			hit.position = origin + dir * b;
			const double e = 0.25;
			const Vec3 p = hit.position;
			const Vec3 g(density(p + Vec3(e, 0, 0)) - density(p - Vec3(e, 0, 0)),
					density(p + Vec3(0, e, 0)) - density(p - Vec3(0, e, 0)),
					density(p + Vec3(0, 0, e)) - density(p - Vec3(0, 0, e)));
			hit.normal = g.length() > 0.0 ? g.normalized() : p.normalized();
			return hit;
		}
		t = t1;
		d0 = d1;
	}
	return hit;
}

} // namespace tp
