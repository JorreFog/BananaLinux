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
	const char* langs[] = { "fi", "it", "pt-br", "ru", "zh-cn", "zh-hant" };
	for (const char* code : langs)
	{
		if (!lang::load(argv[1], code, lang::uiParts()) || !lang::active())
		{ fprintf(stderr, "FAIL %s: not loaded\n", code); fails++; continue; }
		std::string c = code;
		// the key caps: the button's name as printed on the device (a chip "START  Settings")
		expect(lang::tr("START"), "START", (c + ": the START key cap").c_str());
		expect(lang::tr("SELECT"), "SELECT", (c + ": the SELECT key cap").c_str());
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
	lang::load(argv[1], "en", {});
	expect(lang::tr("START"), "START", "en: START");
	if (!fails) fprintf(stderr, "lang-test: all passed\n");
	return fails ? 1 : 0;
}
