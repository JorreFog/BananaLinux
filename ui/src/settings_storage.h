#pragma once
#include <fstream>
#include <string>

namespace banana::storage
{
	inline bool mounted(const std::string& path, const std::string& mounts = "/proc/mounts")
	{
		std::ifstream f(mounts);
		std::string device, at, rest;
		while (f >> device >> at && std::getline(f, rest)) if (at == path) return true;
		return false;
	}
}
