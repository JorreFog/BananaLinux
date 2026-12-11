#include "colors.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <unistd.h>

namespace banana
{
	float ScreenColors::Cal::apply(int ch, float in) const
	{
		float gain = ch == 0 ? red : ch == 1 ? green : blue;
		float v = black + (1 - black) * gain * bright * std::pow(std::max(0.0f, std::min(1.0f, in)), gamma);
		return std::max(0.0f, std::min(1.0f, v));
	}

	uint32_t ScreenColors::Cal::apply(uint32_t c) const
	{
		uint32_t out = c & 0xff000000;
		for (int ch = 0; ch < 3; ch++)
		{
			int sh = 16 - ch * 8;
			float v = apply(ch, ((c >> sh) & 255) / 255.0f);
			out |= (uint32_t)std::lround(v * 255) << sh;
		}
		return out;
	}

	void ColorTable::build(const ScreenColors::Cal& c)
	{
		for (int ch = 0; ch < 3; ch++)
			for (int i = 0; i < 256; i++) lut[ch][i] = (uint8_t)std::lround(c.apply(ch, i / 255.0f) * 255);
	}

	int ScreenColors::tableScreen(int prefer) const
	{
		bool t = corrected(0), b = corrected(1);
		if (t && b) return prefer == 1 ? 1 : 0;
		return t ? 0 : b ? 1 : -1;
	}

	ScreenColors ScreenColors::load(const std::string& path)
	{
		// (a file edited by hand: keys and values trimmed on both sides, names in any case, and a value that isn't a
		// number, or is empty, keeps the default: atof's 0 became the bottom of the range, a strong cast)
		ScreenColors c;
		std::ifstream f(path);
		std::string ln;
		auto trim = [](std::string t) { t.erase(0, t.find_first_not_of(" \t\r")); t.erase(t.find_last_not_of(" \t\r") + 1); return t; };
		auto num = [](const std::string& v, float& out, float lo, float hi)
		{
			char* end = nullptr;
			float x = strtof(v.c_str(), &end);
			if (v.empty() || !end || *end != 0 || x != x) return;
			out = std::max(lo, std::min(hi, x));
		};
		auto field = [&](Cal& cl, const std::string& k, const std::string& v)
		{
			if (k == "red") num(v, cl.red, 0.5f, 1);
			else if (k == "green") num(v, cl.green, 0.5f, 1);
			else if (k == "blue") num(v, cl.blue, 0.5f, 1);
			else if (k == "gamma") num(v, cl.gamma, 0.6f, 1.6f);
			else if (k == "brightness") num(v, cl.bright, 0.4f, 1);
			else if (k == "black") num(v, cl.black, 0, 0.12f);
		};
		// a file from before #74 has one screen's values (screen = top | bottom | none, red .. black): read aside, and
		// taken only when the file has none of its own per screen. Written again with both screens, it keeps them.
		Cal old;
		int oldScreen = -1, target = -1;
		bool perScreen = false;
		while (std::getline(f, ln))
		{
			size_t eq = ln.find('=');
			std::string k = trim(ln.substr(0, eq == std::string::npos ? 0 : eq));
			if (k.empty() || k[0] == '#' || eq == std::string::npos) continue;
			std::string v = trim(ln.substr(eq + 1));
			for (auto& ch : k) ch = (char)tolower((unsigned char)ch);
			std::string lv = v;
			for (auto& ch : lv) ch = (char)tolower((unsigned char)ch);
			if (k == "screen") oldScreen = lv == "top" ? 0 : lv == "bottom" ? 1 : -1;
			else if (k == "target") target = lv == "top" ? TOP : lv == "bottom" ? BOTTOM : lv == "both" ? BOTH : -1;
			else if (k.compare(0, 4, "top.") == 0) { perScreen = true; field(c.cal[0], k.substr(4), v); }
			else if (k.compare(0, 7, "bottom.") == 0) { perScreen = true; field(c.cal[1], k.substr(7), v); }
			else field(old, k, v);
		}
		if (!perScreen && oldScreen >= 0) c.cal[oldScreen] = old;
		// the page opens on what it adjusted last; with nothing kept, on the screen an older file corrected
		if (target >= 0) c.target = target;
		else if (oldScreen >= 0) c.target = oldScreen;
		return c;
	}

	bool ScreenColors::save(const std::string& path) const
	{
		std::string tmp = path + ".new";
		FILE* f = fopen(tmp.c_str(), "w");
		if (!f) return false;
		fprintf(f, "# Settings > Look & sound > Screen colours: each screen's own correction (#74), and the screen the page\n"
			"# adjusts. Per channel out = black + (1 - black) * gain * brightness * in^gamma.\n"
			"target = %s\n", target == TOP ? "top" : target == BOTH ? "both" : "bottom");
		for (int s = 0; s < 2; s++)
		{
			const Cal& cl = cal[s];
			const char* n = s == 0 ? "top" : "bottom";
			fprintf(f, "%s.red = %.2f\n%s.green = %.2f\n%s.blue = %.2f\n%s.gamma = %.2f\n%s.brightness = %.2f\n%s.black = %.3f\n",
				n, cl.red, n, cl.green, n, cl.blue, n, cl.gamma, n, cl.bright, n, cl.black);
		}
		// (an older BananaOS, after a fall back to the other slot, reads only these: the screen the table goes on)
		int s = tableScreen();
		const Cal& cl = s >= 0 ? cal[s] : cal[0];
		fprintf(f, "# For an older BananaOS, which corrects one screen:\n"
			"screen = %s\nred = %.2f\ngreen = %.2f\nblue = %.2f\ngamma = %.2f\nbrightness = %.2f\nblack = %.3f\n",
			s == 0 ? "top" : s == 1 ? "bottom" : "none", cl.red, cl.green, cl.blue, cl.gamma, cl.bright, cl.black);
		bool ok = fflush(f) == 0 && fsync(fileno(f)) == 0;
		ok &= fclose(f) == 0;
		if (!ok || rename(tmp.c_str(), path.c_str()) != 0) { unlink(tmp.c_str()); return false; }
		return true;
	}
}
