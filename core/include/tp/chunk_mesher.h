#pragma once

// Mallado de un chunk del terreno con Surface Nets.
//
// Un chunk es un nodo del quadtree de una cara del cubo: cubre un rectángulo
// [s0, s0 + size] x [t0, t0 + size] de la cara, con N x N celdas. En la
// vertical se apilan capas de N celdas (el vóxel vertical mide lo mismo que
// el horizontal) solo donde hace falta: las que contienen la superficie
// según las alturas de las columnas y las ediciones.
//
// La grilla es curvilínea (s, t, radio): la densidad r - (R + h(s, t)) se
// muestrea una vez por columna para la altura, así que el costo del relieve
// es por columna y no por vóxel. Surface Nets pone un vértice por celda que
// cruza la superficie (promedio de los cruces de sus aristas) y un cuadrilátero
// por arista que cruza. Se muestrea una celda extra de cada lado para que las
// normales coincidan con las del chunk vecino del mismo nivel.
//
// Entre niveles de detalle distintos la malla no coincide exactamente: cada
// chunk lleva un "faldón" que baja desde su borde y tapa las rendijas.
//
// Las posiciones de los vértices son relativas al origen del chunk (en
// float), y el origen se guarda en double: así no se pierde precisión en un
// planeta del tamaño de la Tierra (origen flotante).

#include "tp/terrain_field.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace tp {

struct ChunkKey {
	uint8_t face = 0;
	uint8_t depth = 0;
	uint32_t x = 0, y = 0; // en [0, 2^depth)
};

struct ChunkSettings {
	int cells = 32; // celdas por lado
	int max_layers = 48; // tope de capas verticales por chunk
	double skirt_voxels = 4.0; // largo del faldón en vóxeles
};

struct MeshBuffers {
	std::vector<float> positions; // xyz, relativas al origen del chunk
	std::vector<float> normals; // xyz
	std::vector<float> colors; // rgba
	std::vector<uint32_t> indices; // triángulos, sentido horario visto desde afuera (Godot)
	bool empty() const { return indices.empty(); }
	size_t vertex_count() const { return positions.size() / 3; }
};

// Alturas de las columnas de un chunk (se reutilizan al remallar por ediciones).
struct ColumnData {
	int size = 0; // muestras por lado (cells + 3)
	std::vector<ColumnSample> samples; // size * size
	std::vector<Vec3> directions; // size * size, esfera unitaria
	double min_height = 0.0, max_height = 0.0;
};

struct ChunkMesh {
	ChunkKey key;
	Vec3 origin; // m, coordenadas del planeta
	double voxel = 0.0; // m
	MeshBuffers terrain;
	MeshBuffers water; // superficie del mar donde el terreno queda por debajo
	Vec3 bounds_min, bounds_max; // caja (m, planeta) del contenido del chunk
	std::shared_ptr<const ColumnData> columns;
	int layers = 0;
	double build_ms = 0.0;
};

// Tamaño nominal del vóxel (m) a una profundidad del quadtree.
double chunk_voxel_size(double radius, int depth, int cells);
// Lado nominal de un chunk (m) a una profundidad del quadtree.
double chunk_edge_length(double radius, int depth);
// Rectángulo del chunk en coordenadas de la cara.
void chunk_rect(const ChunkKey &key, double &s0, double &t0, double &size);
// Caja aproximada del chunk para alturas entre hmin y hmax (m).
void chunk_bounds(const ChunkKey &key, double radius, double hmin, double hmax, Vec3 &bmin, Vec3 &bmax);
// ¿La edición alcanza la columna del chunk (con su celda de relleno), a
// cualquier altura? Las más chicas que medio vóxel no cuentan a ese nivel.
// Es una prueba lateral: un pozo hondo o una torre alta siguen contando
// aunque queden lejos de la superficie original del chunk.
bool edit_reaches_chunk(const TerrainEdit &edit, const ChunkKey &key, double radius, int cells);
// Índices de las ediciones que alcanzan la columna del chunk.
std::vector<uint32_t> edits_for_chunk(const EditList &edits, const ChunkKey &key, double radius, int cells);

// Construye la malla de un chunk. columns: alturas ya calculadas para este
// chunk (o nulo para calcularlas).
std::shared_ptr<ChunkMesh> build_chunk(const TerrainSource &source, const EditList &edits, const ChunkKey &key,
		const ChunkSettings &settings, std::shared_ptr<const ColumnData> columns = nullptr);

} // namespace tp
