#pragma once
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <string>

namespace peeled
{
	inline constexpr char version[] = "0.1-dev";
	inline std::string release() { return std::string("PeeledOS ") + version; }

	inline std::string boardId()
	{
		if (const char* board = std::getenv("BANANA_BOARD")) return board;
		std::string board;
		std::ifstream("/etc/banana/board") >> board;
		return board;
	}
	inline constexpr uint32_t cream = 0xffffefc6u, creamShade = 0xffffe6adu, gold = 0xffffcc24u;

	inline bool plusPanels(int width, int height) { return width == 1024 && height == 768; }
}
