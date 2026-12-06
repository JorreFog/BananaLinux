// A PBP's own name (pbp.h): PARAM.SFO's TITLE as banana-scrape's match name for a generic stem, a name that says
// something kept instead, UTF-8 kept, and malformed or cut-short
// files falling back to the file's name without reading past their end.
#include "pbp.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>
using banana::pbp::scrapeName;
using banana::pbp::titleFromBytes;
using banana::pbp::titleFromFile;

static int fails;
static void expect(const std::string& got, const std::string& want, const char* what)
{
	if (got != want) { fprintf(stderr, "FAIL %s: \"%s\", not \"%s\"\n", what, got.c_str(), want.c_str()); fails++; }
}
static void put16(std::string& s, std::size_t at, std::uint16_t v)
{
	s[at] = (char)(v & 0xff); s[at + 1] = (char)(v >> 8);
}
static void put32(std::string& s, std::size_t at, std::uint32_t v)
{
	for (int i = 0; i < 4; i++) s[at + i] = (char)(v >> (8 * i) & 0xff);
}
struct Entry { std::string key, data; std::uint16_t format = 0x0204; };
// a PARAM.SFO: header, index, key table, data table (each value NUL-terminated, its length with the NUL)
static std::string sfo(const std::vector<Entry>& entries)
{
	std::size_t n = entries.size(), keyStart = 20 + 16 * n;
	std::vector<std::uint32_t> keyOffs, dataOffs, dataLens;
	std::string keys, data;
	for (auto& e : entries)
	{
		keyOffs.push_back((std::uint32_t)keys.size());
		keys += e.key;
		keys += '\0';
	}
	std::size_t dataStart = keyStart + keys.size();
	for (auto& e : entries)
	{
		dataOffs.push_back((std::uint32_t)data.size());
		dataLens.push_back((std::uint32_t)e.data.size() + 1);
		data += e.data;
		data += '\0';
	}
	std::string s(20, '\0');
	std::memcpy(&s[0], "\0PSF", 4);
	put32(s, 4, 0x00000101);
	put32(s, 8, (std::uint32_t)keyStart);
	put32(s, 12, (std::uint32_t)dataStart);
	put32(s, 16, (std::uint32_t)n);
	s.resize(20 + 16 * n + keys.size() + data.size(), '\0');
	for (std::size_t i = 0; i < n; i++)
	{
		std::size_t e = 20 + 16 * i;
		put16(s, e, (std::uint16_t)keyOffs[i]);
		put16(s, e + 2, entries[i].format);
		put32(s, e + 4, dataLens[i]);
		put32(s, e + 8, dataLens[i]);
		put32(s, e + 12, dataOffs[i]);
	}
	std::memcpy(&s[keyStart], keys.data(), keys.size());
	std::memcpy(&s[dataStart], data.data(), data.size());
	return s;
}
// a PBP: its 40-byte header, the SFO at 40, ICON0 after it (iconOff: that offset, or 0xffffffff for "just past the SFO")
static std::string pbp(const std::string& sfoBytes, std::uint32_t iconOff = 0xffffffff, std::size_t tail = 64)
{
	std::string p(40, '\0');
	std::memcpy(&p[0], "\0PBP", 4);
	put32(p, 4, 0x00010000);
	put32(p, 8, 40);
	put32(p, 12, iconOff == 0xffffffff ? (std::uint32_t)(40 + sfoBytes.size()) : iconOff);
	p += sfoBytes;
	p += std::string(tail, 'I');
	return p;
}
static void writeFile(const std::string& path, const std::string& bytes)
{
	FILE* f = fopen(path.c_str(), "wb");
	if (!f) { fprintf(stderr, "FAIL can't write %s\n", path.c_str()); fails++; return; }
	fwrite(bytes.data(), 1, bytes.size(), f);
	fclose(f);
}
int main(int argc, char** argv)
{
	std::string dir = argc > 1 ? argv[1] : "/tmp";
	std::string eboot = dir + "/EBOOT.PBP";

	// the common case: CATEGORY first, TITLE second, decoded from little-endian fields
	std::string good = pbp(sfo({ { "CATEGORY", "MG" }, { "TITLE", "A Distinctive Game Title" } }));
	expect(titleFromBytes(good), "A Distinctive Game Title", "the SFO's TITLE");
	expect(titleFromBytes(pbp(sfo({ { "TITLE", "Pok\xc3\xa9mon Rouge Feu" } }))), "Pok\xc3\xa9mon Rouge Feu", "a UTF-8 TITLE");
	expect(titleFromBytes(pbp(sfo({ { "TITLE", "  Padded Title \t" } }))), "Padded Title", "a title's surrounding blanks");

	// EBOOT.PBP: the scrape's name for it is that TITLE, not the file's
	writeFile(eboot, good);
	expect(scrapeName(eboot, "EBOOT"), "A Distinctive Game Title", "the scrape's name for EBOOT.PBP");
	writeFile(dir + "/GAME.PBP", good);
	expect(scrapeName(dir + "/GAME.PBP", "GAME"), "A Distinctive Game Title", "an upper-case .PBP");
	writeFile(dir + "/SLUS-12345.PBP", good);
	expect(scrapeName(dir + "/EBOOT.bin", "EBOOT"), "EBOOT", "a PBP's bytes under another extension");
	expect(scrapeName(dir + "/SLUS-12345.PBP", "SLUS-12345"), "A Distinctive Game Title", "a serial's TITLE");
	// a stem that names the game is kept: the TITLE carries no region tags, and a kana TITLE matches nothing
	// (both files are written, so this is the TITLE against the stem and not the missing-file fallback)
	writeFile(dir + "/Some Game (USA).PBP", good);
	expect(scrapeName(dir + "/Some Game (USA).PBP", "Some Game (USA)"), "Some Game (USA)", "a game's own stem, its region tags kept");
	writeFile(dir + "/Some Game (Japan).PBP", pbp(sfo({ { "TITLE", "\xe3\x82\xaf\xe3\x83\xa9\xe3\x83\x83\xe3\x82\xb7\xe3\x83\xa5" } })));
	expect(scrapeName(dir + "/Some Game (Japan).PBP", "Some Game (Japan)"), "Some Game (Japan)", "a kana TITLE does not replace a stem that names the game");
	expect(scrapeName(dir + "/NoSuchGame.pbp", "NoSuchGame"), "NoSuchGame", "a .pbp that can't be opened");

	// malformed: no title, no crash, no read past the end
	expect(titleFromBytes(""), "", "empty bytes");
	expect(titleFromBytes(good.substr(0, 20)), "", "a header cut short");
	std::string bad = good; bad[0] = 'X';
	expect(titleFromBytes(bad), "", "another file's magic");
	bad = good; put32(bad, 8, 0xfffffff0);
	expect(titleFromBytes(bad), "", "an SFO offset past the end");
	bad = good.substr(0, 40 + 10);
	expect(titleFromBytes(bad), "", "an SFO cut short");
	bad = good; bad[40] = 'X';
	expect(titleFromBytes(bad), "", "another SFO's magic");
	bad = good; put32(bad, 40 + 16, 0xffffffff);
	expect(titleFromBytes(bad), "", "an impossible entry count");
	bad = good; put32(bad, 40 + 8, 0);
	expect(titleFromBytes(bad), "", "a key table before the index");
	bad = good; put32(bad, 40 + 36 + 4, 0xffffffff);
	expect(titleFromBytes(bad), "", "a data length past the end");
	bad = good; put32(bad, 40 + 36 + 12, 0xfffffff0);
	expect(titleFromBytes(bad), "", "a data offset past the end");
	bad = good; put16(bad, 40 + 36 + 2, 0x0404);
	expect(titleFromBytes(bad), "", "an integer TITLE");
	expect(titleFromBytes(pbp(sfo({ { "TITLE", "Bad \xff\xfe UTF-8" } }))), "", "a TITLE that isn't UTF-8");
	expect(titleFromBytes(pbp(sfo({ { "TITLE", "Bad\nTitle" } }))), "", "a TITLE with a control character");
	expect(titleFromBytes(pbp(sfo({ { "TITLE", "\xe0\x80\x80" } }))), "", "an overlong UTF-8 TITLE");
	expect(titleFromBytes(pbp(sfo({ { "TITLE", "" } }))), "", "an empty TITLE");
	expect(titleFromBytes(pbp(sfo({ { "CATEGORY", "MG" } }))), "", "no TITLE at all");

	// the file path answers the same way, and the scrape falls back to the file's name
	writeFile(eboot, good.substr(0, 40 + 10));
	expect(titleFromFile(eboot), "", "a cut-short EBOOT.PBP");
	expect(scrapeName(eboot, "EBOOT"), "EBOOT", "the fallback name for a cut-short EBOOT.PBP");
	writeFile(eboot, pbp(sfo({ { "TITLE", "Bad \xff\xfe UTF-8" } })));
	expect(scrapeName(eboot, "EBOOT"), "EBOOT", "the fallback name for a non-UTF-8 TITLE");
	unlink(eboot.c_str());
	unlink((dir + "/GAME.PBP").c_str());
	unlink((dir + "/SLUS-12345.PBP").c_str());
	unlink((dir + "/Some Game (USA).PBP").c_str());
	unlink((dir + "/Some Game (Japan).PBP").c_str());

	if (!fails) fprintf(stderr, "pbp-test: all passed\n");
	return fails ? 1 : 0;
}
