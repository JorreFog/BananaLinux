// settings.conf made whole at the start (settings_defaults.cpp's normalizeSettings), on a made-up card in a temporary
// folder: Swap A/B and X/Y became two settings (#343), and a card from before keeps both its buttons as they were
#include "settings_defaults.h"
#include "settings_storage.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <string>
#include <unistd.h>
using namespace banana;
static int fails;
static void expect(const std::string& got, const std::string& want, const char* what)
{
	if (got != want) { fprintf(stderr, "FAIL %s: '%s', not '%s'\n", what, got.c_str(), want.c_str()); fails++; }
}
static void card(const std::string& dir, const std::string& text)
{
	std::ofstream(dir + "/settings.conf") << text;
}
static std::string value(const std::string& dir, const std::string& key)
{
	auto s = readSettings(dir);
	auto it = s.find(key);
	return it == s.end() ? "(none)" : it->second;
}
int main()
{
	char tmpl[] = "/tmp/settings-test.XXXXXX";
	if (!mkdtemp(tmpl)) { perror("mkdtemp"); return 1; }
	const std::string d = tmpl;

	// The Plus slot marker exists with or without a card; only a mount at the card path counts.
	const std::string mounts = d + "/mounts";
	{
		std::ofstream f(mounts);
		f << "rootfs / ext4 rw 0 0\n"
		  << "tmpfs /run tmpfs rw 0 0\n";
	}
	expect(banana::storage::mounted("/run/sd2", mounts) ? "yes" : "no", "no", "empty second-card slot is not mounted");
	expect(banana::storage::mounted("/run", mounts) ? "yes" : "no", "yes", "original /run filesystem is mounted");
	{
		std::ofstream f(mounts, std::ios::app);
		f << "/dev/mmcblk1p1 /run/sd2 vfat rw 0 0\n";
	}
	expect(banana::storage::mounted("/run/sd2", mounts) ? "yes" : "no", "yes", "inserted second card is mounted");
	unlink(mounts.c_str());
	// a card from before #343: one row swapped A/B and X/Y together; both stay swapped
	card(d, "nds_swap_ab = on\nra_swap_ab.snes = on\nra_swap_ab.gba = off\n");
	normalizeSettings(d);
	expect(value(d, "nds_swap_ab"), "on", "old card, DS: A/B still swapped");
	expect(value(d, "nds_swap_xy"), "on", "old card, DS: X/Y still swapped");
	expect(value(d, "ra_swap_ab.snes"), "on", "old card, SNES: A/B still swapped");
	expect(value(d, "ra_swap_xy.snes"), "on", "old card, SNES: X/Y still swapped");
	expect(value(d, "ra_swap_xy.gba"), "off", "old card, GBA off: X/Y off");
	expect(value(d, "ra_swap_xy.nes"), "(none)", "a system with no line gets none (the template's, else off)");

	// the request (#343): A/B swapped, X/Y as printed; the start leaves the choice alone
	card(d, "nds_swap_ab = on\nnds_swap_xy = off\nra_swap_ab.snes = on\nra_swap_xy.snes = off\n");
	normalizeSettings(d);
	expect(value(d, "nds_swap_xy"), "off", "DS: X/Y off kept with A/B on");
	expect(value(d, "ra_swap_xy.snes"), "off", "SNES: X/Y off kept with A/B on");
	// ...and a second start changes nothing
	expect(normalizeSettings(d) ? "written" : "same", "same", "a second start writes nothing");

	// X/Y alone
	card(d, "nds_swap_ab = off\nnds_swap_xy = on\n");
	normalizeSettings(d);
	expect(value(d, "nds_swap_ab"), "off", "DS: A/B off kept with X/Y on");
	expect(value(d, "nds_swap_xy"), "on", "DS: X/Y on kept");

	// a value the row doesn't have is put back to off
	card(d, "nds_swap_xy = bogus\nra_swap_xy.snes = bogus\n");
	normalizeSettings(d);
	expect(value(d, "nds_swap_xy"), "off", "DS: X/Y bogus put back");
	expect(value(d, "ra_swap_xy.snes"), "(none)", "SNES: X/Y bogus dropped (no line: off)");
	expect(settingValid("ra_swap_xy.snes", "on") ? "y" : "n", "y", "ra_swap_xy.<system> is a system's own key");

	// Shader's Display appropriate (#273): kept at the start, as the other looks are; a look it doesn't have is off
	card(d, "ra_shader = auto\n");
	normalizeSettings(d);
	expect(value(d, "ra_shader"), "auto", "Shader: Display appropriate kept");
	card(d, "ra_shader = bogus\n");
	normalizeSettings(d);
	expect(value(d, "ra_shader"), "off", "Shader: a look it doesn't have put back to off");

	// a new card: both off
	unlink((d + "/settings.conf").c_str());
	normalizeSettings(d);
	expect(value(d, "nds_swap_ab"), "off", "new card: A/B off");
	expect(value(d, "nds_swap_xy"), "off", "new card: X/Y off");

	unlink((d + "/settings.conf").c_str());
	rmdir(tmpl);
	if (!fails) fprintf(stderr, "settings-test: all passed\n");
	return fails ? 1 : 0;
}
