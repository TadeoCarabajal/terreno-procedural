#pragma once

// Escritor PNG mínimo (sin compresión) para la herramienta de consola.
// No se usa dentro de Godot, que ya tiene su propio Image::save_png.

#include <cstdint>
#include <string>
#include <vector>

namespace tp_tools {

bool write_png_rgb(const std::string &path, int width, int height, const std::vector<uint8_t> &rgb);

} // namespace tp_tools
