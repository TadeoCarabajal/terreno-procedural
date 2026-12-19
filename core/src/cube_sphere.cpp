#include "tp/cube_sphere.h"

#include <algorithm>
#include <cmath>

namespace tp {

namespace {

constexpr double QUARTER_PI = 0.78539816339744830962;

// Ejes de cada cara: punto del cubo = N + a*U + b*V, con a, b en [-1, 1].
struct FaceAxes {
	Vec3 n, u, v;
};

constexpr std::array<FaceAxes, CubeSphere::FACE_COUNT> FACES = { {
		{ { 1, 0, 0 }, { 0, 0, -1 }, { 0, 1, 0 } }, // +X
		{ { -1, 0, 0 }, { 0, 0, 1 }, { 0, 1, 0 } }, // -X
		{ { 0, 1, 0 }, { 1, 0, 0 }, { 0, 0, -1 } }, // +Y
		{ { 0, -1, 0 }, { 1, 0, 0 }, { 0, 0, 1 } }, // -Y
		{ { 0, 0, 1 }, { 1, 0, 0 }, { 0, 1, 0 } }, // +Z
		{ { 0, 0, -1 }, { -1, 0, 0 }, { 0, 1, 0 } }, // -Z
} };

// Deformación tangente: coordenada de grilla s -> coordenada del cubo a.
inline double warp(double s) { return std::tan(s * QUARTER_PI); }
inline double unwarp(double a) { return std::atan(a) / QUARTER_PI; }

// Área de un triángulo esférico sobre la esfera unitaria (exceso esférico).
double spherical_triangle_area(const Vec3 &a, const Vec3 &b, const Vec3 &c) {
	const double num = std::abs(a.dot(b.cross(c)));
	const double den = 1.0 + a.dot(b) + b.dot(c) + c.dot(a);
	return 2.0 * std::atan2(num, den);
}

} // namespace

Vec3 CubeSphere::face_point(int face, double s, double t) {
	const FaceAxes &f = FACES[face];
	return (f.n + f.u * warp(s) + f.v * warp(t)).normalized();
}

CubeSphere::CubeSphere(int resolution, double radius_m) :
		n_(std::max(2, resolution)), radius_(radius_m) {
	const uint32_t total = static_cast<uint32_t>(FACE_COUNT * n_ * n_);
	centers_.resize(total);
	areas_.resize(total);

	const double r2 = radius_ * radius_;
	const double step = 2.0 / n_;
	for (int face = 0; face < FACE_COUNT; ++face) {
		for (int j = 0; j < n_; ++j) {
			for (int i = 0; i < n_; ++i) {
				const double s0 = -1.0 + i * step;
				const double t0 = -1.0 + j * step;
				const uint32_t c = index(face, i, j);
				centers_[c] = face_point(face, s0 + 0.5 * step, t0 + 0.5 * step);

				const Vec3 p00 = face_point(face, s0, t0);
				const Vec3 p10 = face_point(face, s0 + step, t0);
				const Vec3 p11 = face_point(face, s0 + step, t0 + step);
				const Vec3 p01 = face_point(face, s0, t0 + step);
				areas_[c] = r2 * (spherical_triangle_area(p00, p10, p11) + spherical_triangle_area(p00, p11, p01));
			}
		}
	}

	build_neighbors();
}

void CubeSphere::face_coords(const Vec3 &direction, int &face, double &s, double &t) {
	const double ax = std::abs(direction.x);
	const double ay = std::abs(direction.y);
	const double az = std::abs(direction.z);
	if (ax >= ay && ax >= az) {
		face = direction.x >= 0.0 ? 0 : 1;
	} else if (ay >= az) {
		face = direction.y >= 0.0 ? 2 : 3;
	} else {
		face = direction.z >= 0.0 ? 4 : 5;
	}
	const FaceAxes &f = FACES[face];
	const Vec3 cube = direction / direction.dot(f.n);
	s = unwarp(cube.dot(f.u));
	t = unwarp(cube.dot(f.v));
}

uint32_t CubeSphere::locate(const Vec3 &direction) const {
	int face;
	double s, t;
	face_coords(direction, face, s, t);
	const int i = std::clamp(static_cast<int>((s + 1.0) * 0.5 * n_), 0, n_ - 1);
	const int j = std::clamp(static_cast<int>((t + 1.0) * 0.5 * n_), 0, n_ - 1);
	return index(face, i, j);
}

void CubeSphere::build_neighbors() {
	neighbors_.resize(centers_.size());
	const double step = 2.0 / n_;

	for (int face = 0; face < FACE_COUNT; ++face) {
		for (int j = 0; j < n_; ++j) {
			for (int i = 0; i < n_; ++i) {
				const uint32_t c = index(face, i, j);
				Neighbors &nb = neighbors_[c];

				for (int dj = -1; dj <= 1; ++dj) {
					for (int di = -1; di <= 1; ++di) {
						if (di == 0 && dj == 0) {
							continue;
						}
						const int ii = i + di;
						const int jj = j + dj;
						uint32_t other;
						if (ii >= 0 && ii < n_ && jj >= 0 && jj < n_) {
							other = index(face, ii, jj);
						} else {
							// Fuera de la cara: se extrapola el centro virtual sobre el
							// plano de la cara y se busca la celda real que lo contiene
							// en la cara vecina. En las esquinas del cubo esto puede
							// repetir un vecino, por eso se eliminan duplicados.
							const double s = -1.0 + (ii + 0.5) * step;
							const double t = -1.0 + (jj + 0.5) * step;
							other = locate(face_point(face, s, t));
						}
						if (other == c) {
							continue;
						}
						const auto begin = nb.cell.begin();
						const auto end = begin + nb.count;
						if (std::find(begin, end, other) != end) {
							continue;
						}
						nb.cell[nb.count] = other;
						nb.distance[nb.count] = angle_between(centers_[c], centers_[other]) * radius_;
						++nb.count;
					}
				}
			}
		}
	}
}

} // namespace tp
