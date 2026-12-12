// Screen colours (#74): each screen's own correction in screen-colors.conf, a file from before #74 read as the
// screen it corrected, the colour table's screen, and the software correction for the other screen (tests/run.sh
// runs it with a scratch folder)
#include "colors.h"
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>
using namespace banana;
static int fails;
static void check(bool ok, const char* what)
{
	if (!ok) { fprintf(stderr, "FAIL %s\n", what); fails++; }
}
static void write(const std::string& path, const char* text) { std::ofstream(path) << text; }
static std::string read(const std::string& path) { std::ifstream f(path); std::stringstream s; s << f.rdbuf(); return s.str(); }
static bool has(const std::string& text, const std::string& line) { return ("\n" + text).find("\n" + line + "\n") != std::string::npos; }
static bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

int main(int argc, char** argv)
{
	const std::string dir = argc > 1 ? argv[1] : "/tmp";
	const std::string f = dir + "/colors-test.conf";

	// a file from before #74, the bottom corrected: the bottom's values, the top's untouched, the page on the bottom
	write(f, "# old\nscreen = bottom\nred = 0.90\ngreen = 1.00\nblue = 0.95\ngamma = 1.00\nbrightness = 1.00\nblack = 0.000\n");
	ScreenColors c = ScreenColors::load(f);
	check(near(c.cal[1].red, 0.90f) && near(c.cal[1].blue, 0.95f), "an older file's values are the bottom's");
	check(c.cal[0].neutral(), "an older file's bottom correction leaves the top uncorrected");
	check(c.target == ScreenColors::BOTTOM, "an older file's bottom correction opens the page on the bottom");
	check(c.tableScreen() == 1, "the bottom alone corrected: the table on the bottom");

	// the top, in any case (a hand-edited file)
	write(f, "Screen = TOP\n  red = 0.8\ngamma = 1.2\n");
	c = ScreenColors::load(f);
	check(near(c.cal[0].red, 0.8f) && near(c.cal[0].gamma, 1.2f) && c.cal[1].neutral() && c.target == ScreenColors::TOP, "an older file's top correction");
	check(c.tableScreen() == 0, "the top alone corrected: the table on the top");

	// none: nothing corrected (whatever values an older file held), the page on the bottom as before
	write(f, "screen = none\nred = 0.70\n");
	c = ScreenColors::load(f);
	check(c.neutral() && c.target == ScreenColors::BOTTOM && c.tableScreen() == -1, "an older file with no screen corrects nothing");

	// no file: nothing corrected
	c = ScreenColors::load(dir + "/colors-test-missing.conf");
	check(c.neutral() && c.target == ScreenColors::BOTTOM, "no file: no correction");

	// both screens, each its own: kept and read back (a reboot), the target too
	ScreenColors b;
	b.cal[0].red = 0.95f; b.cal[0].gamma = 1.10f;
	b.cal[1].blue = 0.85f; b.cal[1].black = 0.02f;
	b.target = ScreenColors::BOTH;
	check(b.save(f), "saved");
	c = ScreenColors::load(f);
	check(near(c.cal[0].red, 0.95f) && near(c.cal[0].gamma, 1.10f) && near(c.cal[0].blue, 1) && near(c.cal[0].black, 0), "the top's own values read back");
	check(near(c.cal[1].blue, 0.85f) && near(c.cal[1].black, 0.02f) && near(c.cal[1].red, 1) && near(c.cal[1].gamma, 1), "the bottom's own values read back");
	check(c.target == ScreenColors::BOTH, "the page's target (both) read back");
	check(c.tableScreen() == 0 && c.tableScreen(1) == 1, "both corrected: the table on the top, or on a game's screen");
	const std::string text = read(f);
	check(has(text, "target = both") && has(text, "top.red = 0.95") && has(text, "bottom.blue = 0.85") && has(text, "bottom.black = 0.020"), "the file's per-screen lines");
	// an older BananaOS (a fall back to the other slot) reads the plain keys: the screen with the table, its values
	check(has(text, "screen = top") && has(text, "red = 0.95") && has(text, "gamma = 1.10"), "the lines an older BananaOS reads");

	// the per-screen lines win over the older ones, wherever they are in the file
	write(f, "screen = bottom\nred = 0.60\ntop.green = 0.9\n");
	c = ScreenColors::load(f);
	check(near(c.cal[0].green, 0.9f) && c.cal[1].neutral(), "per-screen lines win over an older file's lines");

	// switching what the page adjusts changes neither screen's values (kept and read back with each target)
	for (int t = 0; t < 3; t++)
	{
		ScreenColors s = b;
		s.target = t;
		s.save(f);
		ScreenColors r = ScreenColors::load(f);
		char what[64];
		snprintf(what, sizeof what, "target %d keeps both screens' values", t);
		check(r.cal[0] == b.cal[0] && r.cal[1] == b.cal[1], what);
		check(r.target == t, "the target read back");
	}

	// a hand-edited per-screen file: an empty value and a letter O keep the default, out of range is clamped
	write(f, "target = Top\nTOP.Red =\ntop.green = O.9\n bottom.blue = 0.2\nbottom.gamma = 1.4\n");
	c = ScreenColors::load(f);
	check(c.target == ScreenColors::TOP && near(c.cal[0].red, 1) && near(c.cal[0].green, 1), "a hand-edited value that isn't a number keeps the default");
	check(near(c.cal[1].blue, 0.5f) && near(c.cal[1].gamma, 1.4f), "a hand-edited value out of range is clamped");

	// the software correction (the screen without the table) is the table's curve, to 8 bits, the top byte kept
	{
		ScreenColors::Cal cl;
		cl.red = 0.9f; cl.green = 0.95f; cl.blue = 0.8f; cl.gamma = 1.2f; cl.bright = 0.9f; cl.black = 0.03f;
		ColorTable t;
		t.build(cl);
		bool same = true;
		for (uint32_t v = 0; v < 256; v++)
		{
			uint32_t px = 0xff000000 | v << 16 | (255 - v) << 8 | (v * 7 & 255);
			if (t.map(px) != cl.apply(px)) same = false;
		}
		check(same, "the software correction matches the curve");
		check((t.map(0x12345678) & 0xff000000) == 0x12000000, "the software correction keeps the top byte");
		ColorTable id;
		id.build(ScreenColors::Cal());
		bool ident = true;
		for (uint32_t v = 0; v < 256; v++) if (id.map(v << 16 | v << 8 | v) != (v << 16 | v << 8 | v)) ident = false;
		check(ident, "no correction changes no pixel");
		uint32_t src[3] = { 0xffffffff, 0xff000000, 0xff808080 }, dst[3];
		t.row(dst, src, 3);
		check(dst[0] == cl.apply(src[0]) && dst[1] == cl.apply(src[1]) && dst[2] == cl.apply(src[2]), "a row through the software correction");
	}

	unlink(f.c_str());
	if (!fails) fprintf(stderr, "colors-test: all passed\n");
	return fails ? 1 : 0;
}
