#pragma once
// One atomic commit, and one retry when it fails: the retry is delayed (a panel's power-up or a busy CRTC is not
// gone in the same microsecond) and blocking (the first commit is nonblocking and came back at once), with
// DRM_MODE_ATOMIC_ALLOW_MODESET added. The boot's light-up (kms.cpp's lightBoth) had a failed commit leave a panel
// dark with nothing said about it. Callables here, so a host test can fail the first commit and check the retry's
// flags, its delay and the lines logged, with no DRM device (tests/kms-retry-test.cpp).
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <thread>

namespace banana
{
	// libdrm's DRM_MODE_ATOMIC_ALLOW_MODESET and DRM_MODE_ATOMIC_NONBLOCK (drm_mode.h); kms.cpp checks them against
	// the real ones
	constexpr uint32_t kAtomicAllowModeset = 0x0400;
	constexpr uint32_t kAtomicNonblock = 0x0200;
	// a delayed retry: a hardware commit that failed at the panel's power-up has had no time to settle before this
	constexpr int kRetryDelayMs = 50;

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
	// delay(ms) waits before the retry (a test supplies its own so it can check the wait without taking it)
	template <class Run, class Log, class Delay>
	CommitResult commitWithRetry(Run run, uint32_t flags, Log log, Delay delay)
	{
		CommitResult r;
		errno = 0;
		int result = run(flags);
		r.attempts = 1;
		if (result == 0) { r.ok = true; return r; }
		r.firstErrno = errno ? errno : (result < 0 ? -result : 0);
		log(1, flags, result, r.firstErrno);
		r.retried = true;
		delay(kRetryDelayMs);
		// blocking, not the same immediate NONBLOCK call again; ALLOW_MODESET stays for the modeset this is
		const uint32_t retryFlags = (flags | kAtomicAllowModeset) & ~kAtomicNonblock;
		errno = 0;
		result = run(retryFlags);
		r.attempts = 2;
		if (result == 0) { r.ok = true; log(2, retryFlags, 0, 0); return r; }
		r.retryErrno = errno ? errno : (result < 0 ? -result : 0);
		log(2, retryFlags, result, r.retryErrno);
		return r;
	}

	template <class Run, class Log>
	CommitResult commitWithRetry(Run run, uint32_t flags, Log log)
	{
		return commitWithRetry(run, flags, log, [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); });
	}
}
