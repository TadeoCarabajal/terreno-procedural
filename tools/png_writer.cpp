#include "png_writer.h"

#include <algorithm>
#include <array>
#include <fstream>

namespace tp_tools {

namespace {

uint32_t crc32(const uint8_t *data, size_t len, uint32_t crc = 0xFFFFFFFFu) {
	static std::array<uint32_t, 256> table = [] {
		std::array<uint32_t, 256> t{};
		for (uint32_t i = 0; i < 256; ++i) {
			uint32_t c = i;
			for (int k = 0; k < 8; ++k) {
				c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
			}
			t[i] = c;
		}
		return t;
	}();
	for (size_t i = 0; i < len; ++i) {
		crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
	}
	return crc;
}

void put_u32(std::vector<uint8_t> &v, uint32_t x) {
	v.push_back(static_cast<uint8_t>(x >> 24));
	v.push_back(static_cast<uint8_t>(x >> 16));
	v.push_back(static_cast<uint8_t>(x >> 8));
	v.push_back(static_cast<uint8_t>(x));
}

void write_chunk(std::ofstream &f, const char *type, const std::vector<uint8_t> &data) {
	std::vector<uint8_t> buf;
	put_u32(buf, static_cast<uint32_t>(data.size()));
	buf.insert(buf.end(), type, type + 4);
	buf.insert(buf.end(), data.begin(), data.end());
	const uint32_t crc = crc32(buf.data() + 4, buf.size() - 4) ^ 0xFFFFFFFFu;
	put_u32(buf, crc);
	f.write(reinterpret_cast<const char *>(buf.data()), static_cast<std::streamsize>(buf.size()));
}

} // namespace

bool write_png_rgb(const std::string &path, int width, int height, const std::vector<uint8_t> &rgb) {
	std::ofstream f(path, std::ios::binary);
	if (!f) {
		return false;
	}
	static const uint8_t signature[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
	f.write(reinterpret_cast<const char *>(signature), 8);

	std::vector<uint8_t> ihdr;
	put_u32(ihdr, static_cast<uint32_t>(width));
	put_u32(ihdr, static_cast<uint32_t>(height));
	ihdr.insert(ihdr.end(), { 8, 2, 0, 0, 0 }); // 8 bits, RGB
	write_chunk(f, "IHDR", ihdr);

	// Datos crudos: un byte de filtro (0) por fila.
	std::vector<uint8_t> raw;
	const size_t row = static_cast<size_t>(width) * 3;
	raw.reserve((row + 1) * height);
	for (int y = 0; y < height; ++y) {
		raw.push_back(0);
		raw.insert(raw.end(), rgb.begin() + y * row, rgb.begin() + (y + 1) * row);
	}

	// zlib con bloques "stored" (sin compresión).
	std::vector<uint8_t> z = { 0x78, 0x01 };
	size_t pos = 0;
	while (pos < raw.size() || raw.empty()) {
		const size_t len = std::min<size_t>(65535, raw.size() - pos);
		const bool last = pos + len >= raw.size();
		z.push_back(last ? 1 : 0);
		z.push_back(static_cast<uint8_t>(len & 0xFF));
		z.push_back(static_cast<uint8_t>(len >> 8));
		z.push_back(static_cast<uint8_t>(~len & 0xFF));
		z.push_back(static_cast<uint8_t>((~len >> 8) & 0xFF));
		z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + len);
		pos += len;
		if (raw.empty()) {
			break;
		}
	}
	uint32_t a = 1, b = 0;
	for (uint8_t byte : raw) {
		a = (a + byte) % 65521u;
		b = (b + a) % 65521u;
	}
	put_u32(z, (b << 16) | a);
	write_chunk(f, "IDAT", z);
	write_chunk(f, "IEND", {});
	return static_cast<bool>(f);
}

} // namespace tp_tools
