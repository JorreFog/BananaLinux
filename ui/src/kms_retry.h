#pragma once
// One atomic commit, and one retry of it with DRM_MODE_ATOMIC_ALLOW_MODESET added when it fails: the boot's lit-up
// (kms.cpp's lightBoth) had a failed commit leave a panel dark with nothing said about it. The retry is a plain
// callable here, so a host test can fail the first commit and check the retry's flags and the lines logged, with no
// DRM device (tests/kms-retry-test.cpp).
#include <cerrno>
#include <cstdint>

namespace banana
{
	// libdrm's DRM_MODE_ATOMIC_ALLOW_MODESET (drm_mode.h); kms.cpp checks it against the real one
	constexpr uint32_t kAtomicAllowModeset = 0x0400;

	struct CommitResult
	{
		bool ok = false;
		int attempts = 0;
		bool retried = false;
		int firstErrno = 0;	// the first attempt's, kept even when the retry succeeded
		int retryErrno = 0;
	};

	// run(flags) returns 0 on success, else nonzero with errno set (or the negated errno)
	// log(attempt, flags, result, e) is called for the first failure (attempt 1) and for what the
	// retry came to (attempt 2, result 0 and e 0 on success): one failure is never silent.
	template <class Run, class Log>
	CommitResult commitWithRetry(Run run, uint32_t flags, Log log)
	{
		CommitResult r;
		errno = 0;
		int result = run(flags);
		r.attempts = 1;
		if (result == 0) { r.ok = true; return r; }
		r.firstErrno = errno ? errno : (result < 0 ? -result : 0);
		log(1, flags, result, r.firstErrno);
		r.retried = true;
		const uint32_t retryFlags = flags | kAtomicAllowModeset;
		errno = 0;
		result = run(retryFlags);
		r.attempts = 2;
		if (result == 0) { r.ok = true; log(2, retryFlags, 0, 0); return r; }
		r.retryErrno = errno ? errno : (result < 0 ? -result : 0);
		log(2, retryFlags, result, r.retryErrno);
		return r;
	}
}
