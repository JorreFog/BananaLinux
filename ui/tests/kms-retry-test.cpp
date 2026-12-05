// kms_retry.h: a failed atomic commit is retried once, blocking and after a short delay, with
// DRM_MODE_ATOMIC_ALLOW_MODESET; the first failure and the retry's outcome are logged, and a commit that works is not
// retried (tests/run.sh runs it)
#include "kms_retry.h"
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
using namespace banana;
static int fails;
static void check(bool ok, const char* what)
{
	if (!ok) { fprintf(stderr, "FAIL %s\n", what); fails++; }
}
struct Call
{
	uint32_t flags;
	int result;
	int error;
};
struct Logged
{
	int attempt;
	uint32_t flags;
	int result;
	int error;
};
int main()
{
	const uint32_t base = kAtomicNonblock | 0x0001u;	// DRM_MODE_ATOMIC_NONBLOCK | DRM_MODE_PAGE_FLIP_EVENT

	// both attempts fail: the retry adds ALLOW_MODESET and keeps the rest, and both failures are logged
	{
		std::vector<Call> calls;
		std::vector<Logged> logged;
		auto run = [&](uint32_t f) { calls.push_back({ f, -1, EINVAL }); errno = EINVAL; return -1; };
		auto log = [&](int a, uint32_t f, int r, int e) { logged.push_back({ a, f, r, e }); };
		std::vector<int> delays;
		CommitResult r = commitWithRetry(run, base, log, [&](int ms) { delays.push_back(ms); });
		check(calls.size() == 2 && r.attempts == 2, "two attempts when both commits fail");
		check(!r.ok && r.retried, "a failed retry leaves the commit failed");
		check(calls[0].flags == base, "the first commit keeps the caller's flags");
		check(calls[1].flags == ((base | kAtomicAllowModeset) & ~kAtomicNonblock),
			"the retry adds ALLOW_MODESET, drops NONBLOCK and keeps the other flags");
		check(delays.size() == 1 && delays[0] == kRetryDelayMs, "the retry waits before re-sending the commit");
		check(logged.size() == 2, "both failed attempts are logged");
		check(logged[0].attempt == 1 && logged[0].flags == calls[0].flags && logged[0].error == EINVAL, "the first failure's log names its flags and errno");
		check(logged[1].attempt == 2 && logged[1].flags == calls[1].flags && logged[1].error == EINVAL, "the retry's failure log names its flags and errno");
		check(r.firstErrno == EINVAL && r.retryErrno == EINVAL, "both errnos are kept");
	}

	// the first commit works: no retry, nothing logged
	{
		int calls = 0;
		int logged = 0;
		auto run = [&](uint32_t) { calls++; return 0; };
		CommitResult r = commitWithRetry(run, base, [&](int, uint32_t, int, int) { logged++; });
		check(calls == 1 && r.attempts == 1 && !r.retried, "a working commit is not retried");
		check(logged == 0, "a working commit logs nothing");
		check(r.ok, "a working commit is a success");
	}

	// the retry works: the first failure is still logged, then the retry's success
	{
		std::vector<Logged> logged;
		int n = 0;
		auto run = [&](uint32_t) { if (n++) { errno = 0; return 0; } errno = EBUSY; return -1; };
		CommitResult r = commitWithRetry(run, base, [&](int a, uint32_t f, int res, int e) { logged.push_back({ a, f, res, e }); }, [&](int) {});
		check(r.ok && r.attempts == 2 && r.retried, "the retry's success is the commit's success");
		check(logged.size() == 2, "the failure and the retry's success are both logged");
		check(logged[0].attempt == 1 && logged[0].error == EBUSY, "the original failure is not masked by the retry");
		check(logged[1].attempt == 2 && logged[1].result == 0 && logged[1].flags == ((base | kAtomicAllowModeset) & ~kAtomicNonblock), "the retry's success is logged with its flags");
		check(r.firstErrno == EBUSY, "the original errno is kept");
	}
	// lightBoth's own flags (kms.cpp): ALLOW_MODESET | NONBLOCK | PAGE_FLIP_EVENT. ALLOW_MODESET is already set
	// there, so a retry that only re-adds it sends the very same flags again and changes nothing: the retry has to
	// differ from the commit that failed. (The 3-argument form, so this case also builds against the old header.)
	{
		const uint32_t lightBoth = 0x0400u | 0x0200u | 0x0001u;	// ALLOW_MODESET | NONBLOCK | PAGE_FLIP_EVENT
		std::vector<Call> calls;
		auto run = [&](uint32_t f) { calls.push_back({ f, -1, EBUSY }); errno = EBUSY; return -1; };
		CommitResult r = commitWithRetry(run, lightBoth, [](int, uint32_t, int, int) {});
		check(calls.size() == 2 && r.attempts == 2 && r.retried, "lightBoth's flags: two attempts when both fail");
		check(calls[1].flags != calls[0].flags, "lightBoth's flags: the retry sends different flags than the failed commit");
		check((calls[1].flags & 0x0200u) == 0, "lightBoth's flags: the retry is blocking (NONBLOCK dropped)");
		check((calls[1].flags & 0x0400u) != 0 && (calls[1].flags & 0x0001u) != 0,
			"lightBoth's flags: ALLOW_MODESET and PAGE_FLIP_EVENT stay on the retry");
	}
	if (fails) return 1;
	printf("kms-retry-test: ok\n");
	return 0;
}
