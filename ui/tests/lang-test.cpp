// the menu's language lookup (lang.cpp) on the shipped translations: the button names printed on the handheld
// (START, SELECT on the key caps) stay as they are, while other text the code writes in capitals still takes its
// line's translation (lang-test <dir of the .tsv files>; tests/run.sh runs it)
#include "lang.h"
#include <cstdio>
#include <string>
namespace lang = banana::lang;
static int fails;
static void expect(const std::string& got, const std::string& want, const char* what)
{
	if (got != want) { fprintf(stderr, "FAIL %s: \"%s\", not \"%s\"\n", what, got.c_str(), want.c_str()); fails++; }
}
int main(int argc, char** argv)
{
	if (argc < 2) { fprintf(stderr, "usage: lang-test <lang dir>\n"); return 2; }
	const char* langs[] = { "de", "fi", "it", "pt-br", "ru", "zh-cn", "zh-hant" };
	for (const char* code : langs)
	{
		if (!lang::load(argv[1], code, lang::uiParts()) || !lang::active())
		{ fprintf(stderr, "FAIL %s: not loaded\n", code); fails++; continue; }
		std::string c = code;
		// the key caps: the button's name as printed on the device (a chip "START  Settings")
		expect(lang::tr("START"), "START", (c + ": the START key cap").c_str());
		expect(lang::tr("SELECT"), "SELECT", (c + ": the SELECT key cap").c_str());
		// the Server row's help with what it says of the certificate: each case a line of its own in every language,
		// the server's name and address carried into it (put together from two sentences it matched no line at all)
		for (const std::string& en : {
			std::string("Paired with RomM 5.4.1 at https://romm.example.com. A opens its address and Check certificate. Connect there pairs again. Its certificate isn't checked (Check certificate is off)."),
			std::string("Paired with RomM 5.4.1 at https://romm.example.com. A opens its address and Check certificate. Connect there pairs again. Its certificate is one you trusted on this handheld."),
			std::string("Paired with Test server (Romhost) at https://host.example.com. A pairs again. Its certificate isn't checked (Check certificate is off)."),
			std::string("Paired with Test server (Romhost) at https://host.example.com. A pairs again. Its certificate is one you trusted on this handheld.") })
		{
			const std::string got = lang::tr(en);
			expect(got != en && got.find(".example.com") != std::string::npos ? "translated" : got, "translated", (c + ": the Server row's help with its certificate").c_str());
		}
		// the line itself still translates ("Start" on a button's label)
		expect(lang::tr("Start") == "Start" ? "untranslated" : "translated", "translated", (c + ": Start").c_str());
	}
	// the Files manager's words come with the menu's parts (#404)
	lang::load(argv[1], "zh-cn", lang::uiParts());
	expect(lang::tr("Mark"), "标记", "zh-cn: Files' Mark");
	expect(lang::tr("Unmark"), "取消标记", "zh-cn: Files' Unmark");
	expect(lang::tr("Actions"), "操作", "zh-cn: Files' Actions");
	expect(lang::tr("Folder"), "文件夹", "zh-cn: Files' Folder");
	// (#404) a slot's name may be camelCase: the clipboard's line and the actions' own line are such
	expect(lang::tr("In the clipboard: 1 item. to download, from Card A banana/roms."),
		"剪贴板中：待下载 1 item.，来自 Card A banana/roms。", "zh-cn: the clipboard line's camelCase slot");
	// (the actions' line takes the note after them: a space stands in for an empty one, taken off after; the lead's
	// line takes the actions as its value, so the lead is translated first)
	{
		const std::string actions = "copy, move, rename, delete, unpack, a new folder. B goes up.";
		std::string line = lang::tr("A opens it, Y marks, X: " + actions);
		line = lang::tr(line + " ");
		expect(line, "A 打开，Y 标记，X：复制、移动、重命名、删除、解压、新建文件夹。B 返回上一级。 ", "zh-cn: the actions after the lead");
	}
	// a capitals line with no line of its own still takes the same line's translation in another case (4a67ccc)
	lang::load(argv[1], "fi", lang::uiParts());
	expect(lang::tr("RESUME"), "Jatka", "fi: RESUME (capitals) as Resume");
	expect(lang::tr("Settings"), "Asetukset", "fi: Settings");
	// the durations (#364): the games' time and the Files and Servers pages' times, each one line of its own that a
	// translation's line finds; the units are the ones the same file's other lines use
	struct Dur { const char* code; const char* m; const char* hm; const char* s; const char* min; const char* hmin; };
	const Dur durs[] = {
		{ "zh-cn", "5分", "1时 05分", "5 秒", "5 分钟", "1 小时 5 分钟" },
		{ "zh-hant", "5分", "1時 05分", "5 秒", "5 分鐘", "1 小時 5 分鐘" },
		{ "ru", "5м", "1ч 05м", "5 с", "5 мин", "1 ч 5 мин" },
		{ "fi", "5 min", "1 t 05 min", "5 s", "5 min", "1 h 5 min" },
		{ "de", "5 Min.", "1 Std. 05 Min.", "5 s", "5 Min.", "1 Std. 5 Min." },
	};
	for (const Dur& d : durs)
	{
		std::string c = d.code;
		if (!lang::load(argv[1], d.code, { "menu", "settings", "systems" })) { fprintf(stderr, "FAIL %s: not loaded\n", d.code); fails++; continue; }
		expect(lang::tr("5m"), d.m, (c + ": 5m").c_str());
		expect(lang::tr("1h 05m"), d.hm, (c + ": 1h 05m").c_str());
		expect(lang::tr("5 s"), d.s, (c + ": 5 s").c_str());
		expect(lang::tr("5 min"), d.min, (c + ": 5 min").c_str());
		expect(lang::tr("1 h 5 min"), d.hmin, (c + ": 1 h 5 min").c_str());
		expect(lang::tr("Dream"), "Dream", (c + ": a word ending in m").c_str());
	}
	lang::load(argv[1], "en", {});
	expect(lang::tr("START"), "START", "en: START");
	expect(lang::tr("5m"), "5m", "en: 5m");
	expect(lang::tr("1h 05m"), "1h 05m", "en: 1h 05m");
	expect(lang::tr("1 h 5 min"), "1 h 5 min", "en: 1 h 5 min");
	if (!fails) fprintf(stderr, "lang-test: all passed\n");
	return fails ? 1 : 0;
}
