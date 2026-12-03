// a game's play time without the time away (#338): bananad's /run/banana/away ("<seconds away in all> <since>") read
// as a game starts and ends (away.h)
#include "away.h"
#include <cstdio>
using namespace banana;
static int fails;
static void expect(double got, double want, const char* what)
{
	if (got < want - 0.001 || got > want + 0.001) { fprintf(stderr, "FAIL %s: %.3f, not %.3f\n", what, got, want); fails++; }
}
int main()
{
	expect(awaySeconds("12.500 0.000\n", 1000), 12.5, "not away now: the total");
	expect(awaySeconds("12.500 990.000\n", 1000), 22.5, "away now: the total and the time since");
	expect(awaySeconds("", 1000), 0, "no file (no bananad): nothing away");
	expect(awaySeconds("junk", 1000), 0, "a file that isn't one: nothing away");
	expect(awaySeconds("5 2000\n", 1000), 5, "a since after now (another clock): only the total");
	// #338: 5 minutes played, then 91 minutes on the charger with the lid shut: 5 minutes of play
	expect((double)playSeconds(0, 96 * 60 * 1000.0, 10, 10 + 91 * 60), 300, "the lid shut on the charger isn't play");
	expect((double)playSeconds(0, 600 * 1000.0, 3, 3), 600, "nothing away: all of it");
	expect((double)playSeconds(0, 600 * 1000.0, 50, 0), 600, "bananad started again meanwhile (its total went back): all of it");
	expect((double)playSeconds(0, 60 * 1000.0, 0, 120), 0, "never below 0");
	if (!fails) fprintf(stderr, "away-test: all passed\n");
	return fails ? 1 : 0;
}
