#pragma once
// A game's play time without the time away from it (#338): the lid shut, asleep, or dark and awake on the charger (the
// RG DS Plus doesn't suspend while charging, so the charging light stays on, and a game left that way with the lid
// shut counted every hour as play). bananad keeps /run/banana/away: "<seconds away in all> <since>", on
// CLOCK_MONOTONIC, since 0 when not away now; runGame reads it as the game starts and as it ends.
#include <cstdio>
#include <string>

namespace banana
{
	// the seconds away by nowSec (CLOCK_MONOTONIC) from the file's text; 0 with no file or one that isn't one
	inline double awaySeconds(const std::string& text, double nowSec)
	{
		double total = 0, since = 0;
		if (sscanf(text.c_str(), "%lf %lf", &total, &since) != 2 || total < 0) return 0;
		return total + (since > 0 && since <= nowSec ? nowSec - since : 0);
	}

	// a game's seconds from its start and end (ms) and the seconds away then; a total that went back (bananad started
	// again meanwhile) takes nothing off, rather than too much
	inline long playSeconds(double startMs, double endMs, double away0, double away1)
	{
		double s = (endMs - startMs) / 1000 - (away1 > away0 ? away1 - away0 : 0);
		return s > 0 ? (long)s : 0;
	}
}
