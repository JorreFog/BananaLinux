// the JSON reader's strings (json.cpp): \u escapes as RFC 8259 writes them, a pair of surrogates as one character, a
// surrogate alone as U+FFFD, and an escape that isn't four hex digits, or is cut off by the end, refused. RomM's and
// Romhost's answers, a theme or a companion all come through it, and a server can send anything. Built with
// -fsanitize=address,undefined it also shows that nothing is read past the text
#include "json.h"
#include <cstdio>
#include <string>

using namespace banana;
static int fails;
static void expect(bool ok, const std::string& what) { if (!ok) { fprintf(stderr, "FAIL %s\n", what.c_str()); fails++; } }

static std::string hex(const std::string& s)
{
	std::string r;
	char b[4];
	for (unsigned char c : s) { snprintf(b, sizeof b, "%02x", c); r += b; }
	return r;
}

// valid UTF-8, no surrogate encoded (ED A0..BF), nothing past U+10FFFF
static bool utf8ok(const std::string& s)
{
	for (size_t i = 0; i < s.size();)
	{
		unsigned char c = s[i];
		int n = c < 0x80 ? 0 : (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : (c & 0xf8) == 0xf0 ? 3 : -1;
		if (n < 0 || i + n >= s.size() + (n ? 0 : 1)) return false;
		unsigned cp = n == 0 ? c : n == 1 ? c & 0x1f : n == 2 ? c & 0x0f : c & 0x07;
		for (int k = 1; k <= n; k++) { unsigned char d = s[i + k]; if ((d & 0xc0) != 0x80) return false; cp = cp << 6 | (d & 0x3f); }
		if ((n == 1 && cp < 0x80) || (n == 2 && cp < 0x800) || (n == 3 && cp < 0x10000)) return false;
		if ((cp >= 0xd800 && cp < 0xe000) || cp > 0x10ffff) return false;
		i += n + 1;
	}
	return true;
}

// the text {"a": <lit>} read; its string, or why it was refused
static void reads(const std::string& lit, const std::string& want, const char* what)
{
	std::string why;
	JPtr j = parseJson("{\"a\": " + lit + "}", &why);
	if (!j) { expect(false, std::string(what) + ": refused (" + why + ")"); return; }
	std::string got = j->str("a");
	expect(got == want, std::string(what) + ": " + hex(got) + ", not " + hex(want));
	expect(utf8ok(got), std::string(what) + ": not UTF-8: " + hex(got));
}
static void refuses(const std::string& text, const char* what)
{
	std::string why;
	JPtr j = parseJson(text, &why);
	expect(!j, std::string(what) + ": taken, as " + (j ? hex(j->str("a")) : ""));
	expect(!j || !why.empty(), std::string(what) + ": no reason given");
}

int main()
{
	const std::string FFFD = "\xef\xbf\xbd";
	// the escapes a string may have
	reads("\"\\u0041\\u00e9\\u20AC\"", "A\xc3\xa9\xe2\x82\xac", "\\u of one, two and three bytes, either case");
	reads("\"\\ud83c\\udf4c\"", "\xf0\x9f\x8d\x8c", "a pair of surrogates (U+1F34C)");
	reads("\"\\uDBFF\\uDFFF\"", "\xf4\x8f\xbf\xbf", "the last pair (U+10FFFF)");
	reads("\"\\n\\t\\\"\\\\\\/\"", "\n\t\"\\/", "the one-letter escapes");
	// a surrogate alone (Python writes a file name that isn't UTF-8 so): U+FFFD for it, what follows kept as it is
	reads("\"\\ud800\"", FFFD, "a high surrogate at the string's end");
	reads("\"\\ud800x\"", FFFD + "x", "a high surrogate before a letter");
	reads("\"\\ud800\\u0041\"", FFFD + "A", "a high surrogate before an escape that isn't a low one");
	reads("\"\\ud800\\ud83c\\udf4c\"", FFFD + "\xf0\x9f\x8d\x8c", "a high surrogate before a pair");
	reads("\"\\udc00\"", FFFD, "a low surrogate alone");
	reads("\"\\udfff\\ud800\"", FFFD + FFFD, "a low then a high surrogate");
	reads("\"\\ud800\\n\"", FFFD + "\n", "a high surrogate before another escape");
	// an escape that isn't four hex digits: refused, the string's end never taken as part of it
	refuses("{\"a\": \"\\u12\"}", "\\u12 (the quote and brace read as its digits)");
	refuses("{\"a\": \"\\u12\", \"b\": \"x\"}", "\\u12 followed by more");
	refuses("{\"a\": \"\\u12\"}\"}", "\\u12, its string ended by the next quote");
	refuses("{\"a\": \"\\uZZZZ\"}", "\\uZZZZ");
	refuses("{\"a\": \"\\u00g1\"}", "\\u00g1");
	refuses("{\"a\": \"\\u-001\"}", "\\u-001 (strtoul's sign)");
	refuses("{\"a\": \"\\u+041\"}", "\\u+041 (strtoul's sign)");
	refuses("{\"a\": \"\\u 041\"}", "\\u 041 (strtoul's space)");
	refuses("{\"a\": \"\\u0x41\"}", "\\u0x41 (strtoul's 0x)");
	refuses("{\"a\": \"\\ud83c\\uZZZZ\"}", "a high surrogate before a bad escape");
	refuses("{\"a\": \"\\ud83c\\udf4\"}", "a high surrogate before a short escape");
	// cut off anywhere in an escape: refused, nothing read past the end
	const std::string whole = "{\"a\": \"\\ud83c\\udf4c\"}";
	for (size_t n = 7; n < whole.size() - 2; n++)
	{
		std::string cut = whole.substr(0, n);
		refuses(cut, ("cut after " + std::to_string(n) + " bytes: " + cut).c_str());
	}
	refuses("\"\\", "a backslash at the end");
	refuses("\"\\u", "\\u at the end");
	refuses("\"\\u004", "three digits at the end");
	// a string with a NUL in it is still read whole (a server's \u0000), as one byte
	reads("\"a\\u0000b\"", std::string("a\0b", 3), "\\u0000");
	if (fails) fprintf(stderr, "%d failed\n", fails);
	return fails ? 1 : 0;
}
