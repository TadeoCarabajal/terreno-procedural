#pragma once

// Vector 3D en doble precisión, sin dependencias de Godot.
// El núcleo del motor (carpeta core/) no depende de Godot para poder
// probarse de forma aislada y reutilizarse fuera del editor.

#include <cmath>

namespace tp {

struct Vec3 {
	double x = 0.0;
	double y = 0.0;
	double z = 0.0;

	constexpr Vec3() = default;
	constexpr Vec3(double px, double py, double pz) :
			x(px), y(py), z(pz) {}

	constexpr Vec3 operator+(const Vec3 &o) const { return { x + o.x, y + o.y, z + o.z }; }
	constexpr Vec3 operator-(const Vec3 &o) const { return { x - o.x, y - o.y, z - o.z }; }
	constexpr Vec3 operator*(double s) const { return { x * s, y * s, z * s }; }
	constexpr Vec3 operator/(double s) const { return { x / s, y / s, z / s }; }
	constexpr Vec3 operator-() const { return { -x, -y, -z }; }

	Vec3 &operator+=(const Vec3 &o) {
		x += o.x;
		y += o.y;
		z += o.z;
		return *this;
	}

	constexpr double dot(const Vec3 &o) const { return x * o.x + y * o.y + z * o.z; }
	constexpr Vec3 cross(const Vec3 &o) const {
		return { y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x };
	}
	double length() const { return std::sqrt(dot(*this)); }
	Vec3 normalized() const {
		const double l = length();
		return l > 0.0 ? *this / l : Vec3();
	}
};

inline constexpr Vec3 operator*(double s, const Vec3 &v) { return v * s; }

// Distancia angular (radianes) entre dos puntos de la esfera unitaria.
inline double angle_between(const Vec3 &a, const Vec3 &b) {
	// atan2 es estable también para ángulos muy pequeños.
	return std::atan2(a.cross(b).length(), a.dot(b));
}

} // namespace tp
